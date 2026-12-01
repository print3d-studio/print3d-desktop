#include "PrintedLink.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/ssl/verify_context.hpp>
#include <boost/asio/ssl/verify_mode.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/write.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <random>
#include <thread>
#include <utility>
#include <vector>

namespace Slic3r {

namespace asio = boost::asio;
using tcp      = asio::ip::tcp;
using Bytes    = std::vector<unsigned char>;

namespace {

const char* const PUSH_ALL = "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}";
const size_t      MAX_PACKET = 16000000;

void put_text(Bytes& out, const std::string& s)
{
    out.push_back(static_cast<unsigned char>((s.size() >> 8) & 0xFF));
    out.push_back(static_cast<unsigned char>(s.size() & 0xFF));
    out.insert(out.end(), s.begin(), s.end());
}

Bytes packet(unsigned char type, const Bytes& body)
{
    Bytes out{type};
    size_t n = body.size();
    do {
        unsigned char b = static_cast<unsigned char>(n % 128);
        n /= 128;
        if (n > 0)
            b |= 0x80;
        out.push_back(b);
    } while (n > 0);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::string hex(const unsigned char* data, size_t len)
{
    std::string out;
    char        buf[3];
    for (size_t i = 0; i < len; ++i) {
        std::snprintf(buf, sizeof(buf), "%02x", data[i]);
        out += buf;
    }
    return out;
}

} // namespace

class PrintedLink::Impl : public std::enable_shared_from_this<PrintedLink::Impl>
{
public:
    explicit Impl(Callbacks callbacks)
        : m_callbacks(std::move(callbacks)), m_work(asio::make_work_guard(m_io)), m_retry(m_io), m_deadline(m_io), m_ping(m_io), m_watch(m_io)
    {}

    void run() { m_io.run(); }
    void quit()
    {
        asio::post(m_io, [self = shared_from_this()] {
            self->m_wanted = false;
            self->close();
            self->m_work.reset();
        });
    }

    void start(std::string host, std::string code, std::string serial, std::string pin)
    {
        asio::post(m_io, [self = shared_from_this(), host = std::move(host), code = std::move(code), serial = std::move(serial),
                          pin = std::move(pin)]() mutable {
            self->m_host   = std::move(host);
            self->m_code   = std::move(code);
            self->m_serial = std::move(serial);
            self->m_pin    = std::move(pin);
            self->m_wanted = true;
            self->m_attempt = 0;
            self->open();
        });
    }

    void stop()
    {
        asio::post(m_io, [self = shared_from_this()] {
            self->m_wanted = false;
            self->close();
            self->set(State::Idle, "");
        });
    }

    void send(std::string json)
    {
        asio::post(m_io, [self = shared_from_this(), json = std::move(json)] {
            if (self->m_state == State::Connected && !self->m_serial.empty())
                self->publish("device/" + self->m_serial + "/request", json);
        });
    }

private:
    using Stream = asio::ssl::stream<tcp::socket>;

    void set(State s, const std::string& error)
    {
        if (s == m_state && error == m_error)
            return;
        m_state = s;
        m_error = error;
        if (m_callbacks.on_state)
            m_callbacks.on_state(s, error);
    }

    // Every asynchronous step carries the generation it was started in and gives up when
    // the connection has been closed or reopened since.
    void close()
    {
        ++m_generation;
        m_retry.cancel();
        m_deadline.cancel();
        m_ping.cancel();
        m_watch.cancel();
        if (m_stream) {
            boost::system::error_code ec;
            m_stream->lowest_layer().close(ec);
            // Handlers still queued for this stream hold their own reference.
            m_stream.reset();
        }
        m_resolver.reset();
        m_in.clear();
        m_out.clear();
        m_writing = false;
    }

    void fail(const std::string& message)
    {
        close();
        set(State::Failed, message);
        if (!m_wanted)
            return;
        ++m_attempt;
        const int gen  = m_generation;
        const int wait = std::min(30, 4 * m_attempt);
        m_retry.expires_after(std::chrono::seconds(wait));
        m_retry.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (!ec && self->m_wanted && gen == self->m_generation && self->m_state != State::Connected)
                self->open();
        });
    }

    void open()
    {
        close();
        if (!m_wanted || m_host.empty() || m_code.empty())
            return;
        set(State::Connecting, "");
        m_got_report = m_tried_wildcard = m_stranger = false;
        m_cert_name.clear();
        const int gen = m_generation;

        m_ssl = std::make_unique<asio::ssl::context>(asio::ssl::context::tls_client);
        m_stream = std::make_shared<Stream>(m_io, *m_ssl);
        m_stream->set_verify_mode(asio::ssl::verify_peer);
        m_stream->set_verify_callback([self = shared_from_this(), gen](bool, asio::ssl::verify_context& ctx) {
            if (gen != self->m_generation)
                return false;
            // Only the printer's own certificate (depth 0) is judged; it is self-signed or
            // signed by the maker's private authority, so the chain above it proves nothing.
            X509_STORE_CTX* store = ctx.native_handle();
            if (X509_STORE_CTX_get_error_depth(store) != 0)
                return true;
            X509* cert = X509_STORE_CTX_get_current_cert(store);
            if (cert == nullptr)
                return false;
            unsigned char digest[EVP_MAX_MD_SIZE];
            unsigned int  len = 0;
            if (X509_digest(cert, EVP_sha256(), digest, &len) != 1)
                return false;
            const std::string pin = hex(digest, len);
            char              name[256] = {0};
            if (X509_NAME_get_text_by_NID(X509_get_subject_name(cert), NID_commonName, name, sizeof(name)) > 0)
                self->m_cert_name = name;
            if (self->m_pin.empty()) {
                self->m_seen_pin = pin; // kept once the printer has accepted the access code
                return true;
            }
            if (pin == self->m_pin)
                return true;
            self->m_stranger = true;
            return false;
        });

        m_resolver = std::make_shared<tcp::resolver>(m_io);
        auto stream   = m_stream;
        auto resolver = m_resolver;
        resolver->async_resolve(m_host, "8883",
            [self = shared_from_this(), gen, stream, resolver](const boost::system::error_code& ec, tcp::resolver::results_type results) {
                if (gen != self->m_generation)
                    return;
                if (ec) {
                    self->fail("Can't find that address. Check the numbers.");
                    return;
                }
                asio::async_connect(stream->lowest_layer(), results,
                    [self, gen, stream](const boost::system::error_code& ec, const tcp::endpoint&) {
                        if (gen != self->m_generation)
                            return;
                        if (ec) {
                            self->fail(ec == asio::error::connection_refused ?
                                "The printer refused the connection. Check that LAN Only Mode and Developer Mode are on." :
                                "Can't reach that address. Check the numbers, and that this computer is on the same network as the printer.");
                            return;
                        }
                        stream->async_handshake(asio::ssl::stream_base::client, [self, gen, stream](const boost::system::error_code& ec) {
                            if (gen != self->m_generation)
                                return;
                            if (ec) {
                                self->fail(self->m_stranger ?
                                    "This is not the printer that was set up at this address. Forget the printer and add it again if it was replaced." :
                                    "Can't reach the printer (" + ec.message() + ").");
                                return;
                            }
                            self->send_connect();
                            self->read();
                        });
                    });
            });

        // Nothing at that address answers within the time limit.
        m_deadline.expires_after(std::chrono::seconds(14));
        m_deadline.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (!ec && gen == self->m_generation && self->m_state == State::Connecting)
                self->fail("Nothing answered at that address. Check the numbers, and that this computer is on the same network as the printer.");
        });
    }

    // ---- writing ----

    void write(unsigned char type, const Bytes& body)
    {
        if (!m_stream)
            return;
        m_out.push_back(packet(type, body));
        if (!m_writing)
            flush();
    }

    void flush()
    {
        if (!m_stream || m_out.empty()) {
            m_writing = false;
            return;
        }
        m_writing     = true;
        const int gen = m_generation;
        auto stream   = m_stream;
        asio::async_write(*stream, asio::buffer(m_out.front()),
            [self = shared_from_this(), gen, stream](const boost::system::error_code& ec, size_t) {
                if (gen != self->m_generation)
                    return;
                if (ec) {
                    self->fail("The connection to the printer dropped.");
                    return;
                }
                self->m_out.pop_front();
                self->flush();
            });
    }

    void send_connect()
    {
        std::random_device rd;
        char               id[32];
        std::snprintf(id, sizeof(id), "printed-%06x", static_cast<unsigned>(rd() & 0xFFFFFF));
        Bytes body;
        put_text(body, "MQTT");
        body.push_back(4);    // protocol level 3.1.1
        body.push_back(0xC2); // user name, password, clean session
        body.push_back(0);
        body.push_back(60);   // keep alive, seconds
        put_text(body, id);
        put_text(body, "bblp"); // the user name every Bambu printer expects on its local channel
        put_text(body, m_code);
        write(0x10, body);
    }

    void subscribe(const std::string& topic)
    {
        m_packet_id = m_packet_id == 0xFFFF ? 1 : static_cast<uint16_t>(m_packet_id + 1);
        Bytes body{static_cast<unsigned char>(m_packet_id >> 8), static_cast<unsigned char>(m_packet_id & 0xFF)};
        put_text(body, topic);
        body.push_back(0);
        write(0x82, body);
    }

    void publish(const std::string& topic, const std::string& payload)
    {
        Bytes body;
        put_text(body, topic);
        body.insert(body.end(), payload.begin(), payload.end());
        write(0x30, body);
    }

    // ---- reading ----

    void read()
    {
        if (!m_stream)
            return;
        const int gen = m_generation;
        auto stream   = m_stream;
        stream->async_read_some(asio::buffer(m_chunk),
            [self = shared_from_this(), gen, stream](const boost::system::error_code& ec, size_t n) {
                if (gen != self->m_generation)
                    return;
                if (ec) {
                    self->fail("The connection to the printer dropped.");
                    return;
                }
                self->m_in.insert(self->m_in.end(), self->m_chunk.begin(), self->m_chunk.begin() + n);
                self->drain();
                if (gen == self->m_generation)
                    self->read();
            });
    }

    void drain()
    {
        for (;;) {
            if (m_in.size() < 2)
                return;
            if (m_in.size() > MAX_PACKET) {
                fail("The printer sent something printed could not read.");
                return;
            }
            size_t length = 0, scale = 1, used = 1;
            bool   complete = false;
            while (used < m_in.size() && used < 5) {
                const unsigned char b = m_in[used];
                length += static_cast<size_t>(b & 0x7F) * scale;
                scale *= 128;
                ++used;
                if ((b & 0x80) == 0) {
                    complete = true;
                    break;
                }
            }
            if (!complete) {
                if (m_in.size() >= 5)
                    fail("The printer sent something printed could not read.");
                return;
            }
            const size_t total = used + length;
            if (m_in.size() < total)
                return;
            const unsigned char head = m_in[0];
            const Bytes         body(m_in.begin() + used, m_in.begin() + total);
            m_in.erase(m_in.begin(), m_in.begin() + total);
            const int gen = m_generation;
            handle(head, body);
            if (gen != m_generation)
                return;
        }
    }

    void handle(unsigned char head, const Bytes& body)
    {
        switch (head >> 4) {
        case 2: { // CONNACK
            const int rc = body.size() >= 2 ? body[1] : 255;
            if (rc != 0) {
                // A wrong code will not fix itself, so stop retrying.
                if (rc == 4 || rc == 5)
                    m_wanted = false;
                close();
                set(State::Failed, (rc == 4 || rc == 5) ?
                    "The printer did not accept that access code. Check it on the printer's network screen." :
                    "The printer refused the connection (code " + std::to_string(rc) + ").");
                return;
            }
            m_attempt = 0;
            m_deadline.cancel();
            if (m_pin.empty() && !m_seen_pin.empty()) {
                m_pin = m_seen_pin;
                if (m_callbacks.on_pin)
                    m_callbacks.on_pin(m_pin);
            }
            if (m_serial.empty() && !m_cert_name.empty())
                m_serial = m_cert_name;
            if (m_serial.empty()) {
                m_tried_wildcard = true;
                subscribe("device/+/report");
            } else
                subscribe("device/" + m_serial + "/report");
            start_ping();
            const int gen = m_generation;
            // No report on the expected channel: listen on every channel and learn the right
            // one from the first report. Still nothing: say so.
            m_watch_step = 0;
            m_watch.expires_after(std::chrono::seconds(6));
            m_watch.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) { self->watch(ec, gen); });
            break;
        }
        case 9: // SUBACK
            if (!m_serial.empty())
                publish("device/" + m_serial + "/request", PUSH_ALL);
            break;
        case 3: { // PUBLISH
            if (body.size() < 2)
                return;
            const size_t tl = (static_cast<size_t>(body[0]) << 8) | body[1];
            if (body.size() < 2 + tl)
                return;
            const std::string topic(body.begin() + 2, body.begin() + 2 + tl);
            size_t            off = 2 + tl;
            const int         qos = (head >> 1) & 3;
            if (qos > 0) {
                if (body.size() < off + 2)
                    return;
                if (qos == 1)
                    write(0x40, Bytes{body[off], body[off + 1]});
                off += 2;
            }
            const std::string payload(body.begin() + off, body.end());
            if (m_serial.empty()) {
                // device/<serial>/report
                const size_t a = topic.find('/'), b = topic.rfind('/');
                if (a != std::string::npos && b != a && topic.compare(0, a, "device") == 0 && topic.compare(b + 1, std::string::npos, "report") == 0) {
                    m_serial = topic.substr(a + 1, b - a - 1);
                    publish("device/" + m_serial + "/request", PUSH_ALL);
                }
            }
            if (!m_got_report) {
                m_got_report = true;
                m_watch.cancel();
                if (!m_serial.empty() && m_callbacks.on_serial)
                    m_callbacks.on_serial(m_serial);
                set(State::Connected, "");
            }
            if (m_callbacks.on_report)
                m_callbacks.on_report(payload);
            break;
        }
        default:
            break; // PINGRESP and anything else needs no answer
        }
    }

    void watch(const boost::system::error_code& ec, int gen)
    {
        if (ec || gen != m_generation || m_got_report)
            return;
        if (m_watch_step == 0) {
            m_watch_step = 1;
            if (!m_tried_wildcard) {
                m_tried_wildcard = true;
                m_serial.clear();
                subscribe("device/+/report");
            }
            m_watch.expires_after(std::chrono::seconds(14));
            m_watch.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec2) { self->watch(ec2, gen); });
        } else
            fail("Connected, but the printer is not sending its status. Check that Developer Mode is on.");
    }

    void start_ping()
    {
        const int gen = m_generation;
        m_ping.expires_after(std::chrono::seconds(25));
        m_ping.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (ec || gen != self->m_generation)
                return;
            self->write(0xC0, {});
            self->start_ping();
        });
    }

    Callbacks                                                 m_callbacks;
    asio::io_context                                          m_io;
    asio::executor_work_guard<asio::io_context::executor_type> m_work;
    asio::steady_timer                                        m_retry, m_deadline, m_ping, m_watch;
    std::unique_ptr<asio::ssl::context>                       m_ssl;
    std::shared_ptr<Stream>                                   m_stream;
    std::shared_ptr<tcp::resolver>                            m_resolver;
    std::array<unsigned char, 65536>                          m_chunk{};
    Bytes                                                     m_in;
    std::deque<Bytes>                                         m_out;
    bool                                                      m_writing{false};

    std::string m_host, m_code, m_serial, m_pin, m_seen_pin, m_cert_name, m_error;
    State       m_state{State::Idle};
    bool        m_wanted{false}, m_got_report{false}, m_tried_wildcard{false}, m_stranger{false};
    int         m_attempt{0}, m_generation{0}, m_watch_step{0};
    uint16_t    m_packet_id{1};
};

PrintedLink::PrintedLink(Callbacks callbacks) : m_impl(std::make_shared<Impl>(std::move(callbacks)))
{
    // The thread keeps the implementation alive until its loop has ended.
    std::thread([impl = m_impl] {
        try {
            impl->run();
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "printed link thread stopped: " << e.what();
        }
    }).detach();
}

PrintedLink::~PrintedLink() { m_impl->quit(); }

void PrintedLink::start(const std::string& host, const std::string& code, const std::string& serial, const std::string& pin)
{
    m_impl->start(host, code, serial, pin);
}

void PrintedLink::stop() { m_impl->stop(); }

void PrintedLink::send(const std::string& json) { m_impl->send(json); }

} // namespace Slic3r
