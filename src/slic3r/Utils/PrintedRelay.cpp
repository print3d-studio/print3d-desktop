#include "PrintedRelay.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN // asio brings its own winsock2.h; the full windows.h would bring the old winsock.h first
#endif
// Before any OpenSSL header: wincrypt.h names some of OpenSSL's types too, and OpenSSL undoes that only when it comes second.
#include <windows.h>
#include <wincrypt.h>
#endif

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/ssl/verify_mode.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/stream_traits.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/field.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <boost/beast/websocket/rfc6455.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <boost/beast/websocket/stream.hpp>
#include <boost/system/error_code.hpp>

#include <nlohmann/json.hpp>

#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace Slic3r {

namespace {

using json          = nlohmann::json;
namespace asio      = boost::asio;
namespace beast     = boost::beast;
namespace websocket = beast::websocket;
using tcp           = asio::ip::tcp;
using error_code    = boost::system::error_code;
using State         = PrintedRelay::State;

constexpr std::size_t MAX_MESSAGE = 16 * 1024 * 1024; // a model as text is at most 8 MB
constexpr int         CLOSE_REPLACED   = 4000;        // the relay's codes (home.ts)
constexpr int         CLOSE_SIGNED_OUT = 4001;

struct Address
{
    bool        tls{true};
    std::string host, port;
};

bool parse(const std::string& url, Address& out)
{
    std::string rest;
    if (url.rfind("https://", 0) == 0) {
        out.tls = true;
        rest    = url.substr(8);
    } else if (url.rfind("http://", 0) == 0) {
        out.tls = false;
        rest    = url.substr(7);
    } else
        return false;
    const size_t slash = rest.find('/');
    if (slash != std::string::npos)
        rest = rest.substr(0, slash);
    const size_t colon = rest.rfind(':');
    out.host = colon == std::string::npos ? rest : rest.substr(0, colon);
    out.port = colon == std::string::npos ? (out.tls ? "443" : "80") : rest.substr(colon + 1);
    return !out.host.empty();
}

std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// What one attempt ended with.
struct Ended
{
    bool was_up{false};
    bool refused{false};
    bool replaced{false};
};

// One connection, from dialling to its end. S is the WebSocket over TLS, or over plain TCP
// for a relay on this computer.
template<class S> class Session : public std::enable_shared_from_this<Session<S>>
{
public:
    Session(std::shared_ptr<asio::io_context> io, S ws, Address address, std::string key, PrintedRelay::Callbacks callbacks, Ended& ended)
        : m_io(std::move(io)), m_resolver(*m_io), m_ws(std::move(ws)), m_address(std::move(address)), m_key(std::move(key)), m_callbacks(std::move(callbacks)), m_ended(ended)
    {}

    void run()
    {
        auto self = this->shared_from_this();
        m_resolver.async_resolve(m_address.host, m_address.port, [self](error_code ec, tcp::resolver::results_type found) {
            if (ec)
                return;
            beast::get_lowest_layer(self->m_ws).expires_after(std::chrono::seconds(15));
            beast::get_lowest_layer(self->m_ws).async_connect(found, [self](error_code ec, const tcp::endpoint&) {
                if (ec)
                    return;
                self->secure();
            });
        });
    }

private:
    void secure(); // the TLS step, or straight on for plain TCP

    void upgrade()
    {
        auto self = this->shared_from_this();
        beast::get_lowest_layer(m_ws).expires_never(); // the WebSocket keeps its own time from here
        websocket::stream_base::timeout time{};
        time.handshake_timeout = std::chrono::seconds(15);
        time.idle_timeout      = std::chrono::seconds(50); // a ping after 25 quiet seconds; gone after 50
        time.keep_alive_pings  = true;
        m_ws.set_option(time);
        m_ws.read_message_max(MAX_MESSAGE);
        const std::string key = m_key;
        m_ws.set_option(websocket::stream_base::decorator([key](websocket::request_type& req) {
            req.set(beast::http::field::authorization, "Bearer " + key);
            req.set(beast::http::field::user_agent, "PRINT3D");
        }));
        m_ws.async_handshake(m_answer, m_address.host, "/v1/home", [self](error_code ec) {
            if (ec) {
                self->m_ended.refused = self->m_answer.result_int() == 401;
                return;
            }
            self->m_ended.was_up = true;
            json tools = json::parse(self->m_callbacks.tools ? self->m_callbacks.tools() : std::string("[]"), nullptr, false);
            if (!tools.is_array())
                tools = json::array();
            self->write(dump({{"t", "hello"}, {"tools", tools}}));
            if (self->m_callbacks.on_state)
                self->m_callbacks.on_state(State::Up);
            self->read();
        });
    }

    void read()
    {
        auto self = this->shared_from_this();
        m_ws.async_read(m_buffer, [self](error_code ec, std::size_t) {
            if (ec) {
                const int code       = static_cast<int>(self->m_ws.reason().code);
                self->m_ended.replaced = code == CLOSE_REPLACED;
                self->m_ended.refused  = code == CLOSE_SIGNED_OUT;
                return;
            }
            const std::string text = beast::buffers_to_string(self->m_buffer.data());
            self->m_buffer.consume(self->m_buffer.size());
            self->took(text);
            self->read();
        });
    }

    void took(const std::string& text)
    {
        const json m = json::parse(text, nullptr, false);
        if (m.is_object() && m.value("t", std::string()) == "video") {
            if (m_callbacks.video)
                m_callbacks.video(m.value("on", false));
            return;
        }
        if (m.is_object() && m.value("t", std::string()) == "ask" && m.contains("id") && m["id"].is_string()) {
            took_ask(m);
            return;
        }
        if (!m.is_object() || m.value("t", std::string()) != "call" || !m.contains("id") || !m["id"].is_string())
            return;
        const std::string id      = m["id"].get<std::string>();
        const std::string tool    = m.contains("tool") && m["tool"].is_string() ? m["tool"].get<std::string>() : std::string();
        const std::string args    = m.contains("args") && m["args"].is_object() ? dump(m["args"]) : std::string("{}");
        const std::string link    = m.contains("link") && m["link"].is_string() ? m["link"].get<std::string>() : std::string();
        const std::string link_id = m.contains("link_id") && m["link_id"].is_string() ? m["link_id"].get<std::string>() : std::string();
        auto self = this->shared_from_this();
        // Carried out on its own thread: the app may take a minute over a slice.
        std::thread([self, id, tool, args, link, link_id] {
            json result;
            try {
                result = json::parse(self->m_callbacks.call ? self->m_callbacks.call(tool, args, link_id, link) : std::string(), nullptr, false);
            } catch (const std::exception&) {
                result = json();
            }
            if (!result.is_object())
                result = {{"content", json::array({{{"type", "text"}, {"text", "PRINT3D could not do that."}}})}, {"isError", true}};
            const std::string reply = dump({{"t", "reply"}, {"id", id}, {"result", result}});
            asio::post(*self->m_io, [self, reply] { self->write(reply); });
        }).detach();
    }

    // A phone's ask, carried out on its own thread like a call.
    void took_ask(const json& m)
    {
        const std::string id     = m["id"].get<std::string>();
        const std::string what   = m.contains("what") && m["what"].is_string() ? m["what"].get<std::string>() : std::string();
        const std::string args   = m.contains("args") && m["args"].is_object() ? dump(m["args"]) : std::string("{}");
        const std::string device = m.contains("device") && m["device"].is_string() ? m["device"].get<std::string>() : std::string();
        auto self = this->shared_from_this();
        std::thread([self, id, what, args, device] {
            json got;
            try {
                got = json::parse(self->m_callbacks.ask ? self->m_callbacks.ask(what, args, device) : std::string(), nullptr, false);
            } catch (const std::exception&) {
                got = json();
            }
            json answer = {{"t", "answer"}, {"id", id}, {"ok", got.is_object() && got.value("ok", false)}};
            if (got.is_object() && got.contains("data"))
                answer["data"] = got["data"];
            if (!got.is_object())
                answer["error"] = "failed";
            else if (got.contains("error") && got["error"].is_string())
                answer["error"] = got["error"];
            const std::string text = dump(answer);
            asio::post(*self->m_io, [self, text] { self->write(text); });
        }).detach();
    }

    // On the line's thread only.
    void write(std::string text)
    {
        m_out.push_back({std::move(text), false});
        if (m_out.size() == 1)
            write_next();
    }

public:
    void write_text(std::string text) { write(std::move(text)); } // on the line's thread

    // A live-video frame, on the line's thread. If frames are piling up (a slow upload), the
    // rest are dropped until the next key frame, so the phone never sees a broken picture.
    void write_video(std::string frame, bool key)
    {
        size_t queued = 0;
        for (const auto& o : m_out)
            queued += o.second ? 1 : 0;
        // A slow line drops pictures until the next key frame, which shows as a skip of a few
        // seconds; about a second of video may wait before that happens (was 6 pictures).
        constexpr size_t most = 24;
        if (queued >= most)
            m_skip_to_key = true;
        if (m_skip_to_key && (!key || queued >= most))
            return;
        m_skip_to_key = false;
        m_out.push_back({std::move(frame), true});
        if (m_out.size() == 1)
            write_next();
    }

private:
    void write_next()
    {
        auto self = this->shared_from_this();
        m_ws.binary(m_out.front().second);
        m_ws.async_write(asio::buffer(m_out.front().first), [self](error_code ec, std::size_t) {
            if (ec) {
                error_code ignored;
                beast::get_lowest_layer(self->m_ws).socket().close(ignored);
                return;
            }
            self->m_out.pop_front();
            if (!self->m_out.empty())
                self->write_next();
        });
    }

    std::shared_ptr<asio::io_context>  m_io;
    tcp::resolver                      m_resolver;
    S                                  m_ws;
    Address                            m_address;
    std::string                        m_key;
    PrintedRelay::Callbacks            m_callbacks;
    Ended&                             m_ended; // outlives the session's run: the dialling loop owns it
    beast::flat_buffer                 m_buffer;
    websocket::response_type           m_answer;
    std::deque<std::pair<std::string, bool>> m_out; // text, or binary (video)
    bool                               m_skip_to_key{false};
};

using Plain  = websocket::stream<beast::tcp_stream>;
using Secure = websocket::stream<beast::ssl_stream<beast::tcp_stream>>;

template<> void Session<Plain>::secure() { upgrade(); }

template<> void Session<Secure>::secure()
{
    auto self = this->shared_from_this();
    // The relay's name goes in the hello (it shares its address with other sites) and is
    // checked against its certificate.
    if (!SSL_set_tlsext_host_name(m_ws.next_layer().native_handle(), m_address.host.c_str()))
        return;
    m_ws.next_layer().set_verify_mode(asio::ssl::verify_peer);
    m_ws.next_layer().set_verify_callback(asio::ssl::host_name_verification(m_address.host));
    m_ws.next_layer().async_handshake(asio::ssl::stream_base::client, [self](error_code ec) {
        if (ec)
            return;
        self->upgrade();
    });
}

} // namespace

class PrintedRelay::Impl
{
public:
    ~Impl() { stop(); }

    void start(const std::string& url, const std::string& key, Callbacks callbacks)
    {
        stop();
        Address address;
        if (!parse(url, address) || key.empty())
            return;
        m_stop   = false;
        m_thread = std::thread([this, address, key, callbacks] { loop(address, key, callbacks); });
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
            if (m_hang_up)
                m_hang_up();
        }
        m_wake.notify_all();
        if (m_thread.joinable())
            m_thread.join();
    }

private:
    void loop(const Address& address, const std::string& key, const Callbacks& callbacks)
    {
        auto say = [&callbacks](State s) {
            if (callbacks.on_state)
                callbacks.on_state(s);
        };
        int wait = 2;
        while (!m_stop) {
            say(State::Dialling);
            Ended ended;
            try {
                auto io = std::make_shared<asio::io_context>(1);
                if (address.tls) {
                    asio::ssl::context tls(asio::ssl::context::tls_client);
                    error_code         ignored;
                    tls.set_default_verify_paths(ignored);
#if defined(__APPLE__)
                    // The app's own OpenSSL knows no authorities on a Mac; the system keeps a list here.
                    tls.load_verify_file("/etc/ssl/cert.pem", ignored);
#elif defined(_WIN32)
                    // Nor on Windows: the authorities Windows trusts are read from its own store.
                    if (HCERTSTORE roots = CertOpenSystemStoreW(0, L"ROOT")) {
                        X509_STORE*    store = SSL_CTX_get_cert_store(tls.native_handle());
                        PCCERT_CONTEXT c     = nullptr;
                        while ((c = CertEnumCertificatesInStore(roots, c)) != nullptr) {
                            const unsigned char* der = c->pbCertEncoded;
                            if (X509* x = d2i_X509(nullptr, &der, static_cast<long>(c->cbCertEncoded))) {
                                X509_STORE_add_cert(store, x);
                                X509_free(x);
                            }
                        }
                        CertCloseStore(roots, 0);
                    }
#endif
                    auto session = std::make_shared<Session<Secure>>(io, Secure(*io, tls), address, key, callbacks, ended);
                    run(io, session);
                } else {
                    auto session = std::make_shared<Session<Plain>>(io, Plain(*io), address, key, callbacks, ended);
                    run(io, session);
                }
            } catch (const std::exception&) {
                // dialled again below
            }
            if (m_stop)
                break;
            if (ended.refused || ended.replaced) {
                // Dialling again would not help (a dead key), or would only take the line back
                // from the user's other computer. The owner starts it again when things change.
                say(ended.refused ? State::Refused : State::Replaced);
                return;
            }
            wait = ended.was_up ? 2 : std::min(wait * 2, 60);
            say(State::Dialling);
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait_for(lock, std::chrono::seconds(wait), [this] { return m_stop.load(); });
        }
        say(State::Off);
    }

    template<class T> void run(const std::shared_ptr<asio::io_context>& io, const std::shared_ptr<T>& session)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_stop)
                return;
            // Stopping the loop ends the attempt wherever it has got to (looking the relay up,
            // connecting, or connected); the relay sees the line drop.
            m_hang_up = [io] { io->stop(); };
            m_send_video = [io, weak = std::weak_ptr<T>(session)](std::string frame, bool key) {
                asio::post(*io, [weak, frame = std::move(frame), key]() mutable {
                    if (auto s = weak.lock())
                        s->write_video(std::move(frame), key);
                });
            };
            m_send = [io, weak = std::weak_ptr<T>(session)](std::string text) {
                asio::post(*io, [weak, text = std::move(text)]() mutable {
                    if (auto s = weak.lock())
                        s->write_text(std::move(text));
                });
            };
        }
        session->run();
        io->run();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_hang_up    = nullptr;
        m_send_video = nullptr;
        m_send       = nullptr;
    }

public:
    bool send(std::string text)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_send)
            return false;
        m_send(std::move(text));
        return true;
    }

    void send_video(std::string frame, bool key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_send_video)
            m_send_video(std::move(frame), key);
    }

private:

    std::thread             m_thread;
    std::mutex              m_mutex;
    std::condition_variable m_wake;
    std::atomic<bool>       m_stop{true};
    std::function<void()>   m_hang_up;
    std::function<void(std::string, bool)> m_send_video;
    std::function<void(std::string)>       m_send;
};

PrintedRelay::PrintedRelay() : m_impl(std::make_shared<Impl>()) {}
PrintedRelay::~PrintedRelay() { m_impl->stop(); }

void PrintedRelay::start(const std::string& url, const std::string& key, Callbacks callbacks) { m_impl->start(url, key, std::move(callbacks)); }
void PrintedRelay::stop() { m_impl->stop(); }
bool PrintedRelay::send(std::string text) { return m_impl->send(std::move(text)); }
void PrintedRelay::send_video(std::string frame, bool key) { m_impl->send_video(std::move(frame), key); }

} // namespace Slic3r
