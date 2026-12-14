#include "PrintedFinder.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/multicast.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/socket_base.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/write.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/socket.h>
#endif

namespace Slic3r {

namespace asio = boost::asio;
using udp      = asio::ip::udp;
using tcp      = asio::ip::tcp;

namespace {

const char* const GROUP = "239.255.255.250";
const std::array<unsigned short, 2> PORTS = {2021, 1990};
const char* const SEARCH =
    "M-SEARCH * HTTP/1.1\r\n"
    "HOST: 239.255.255.250:1990\r\n"
    "MAN: \"ssdp:discover\"\r\n"
    "MX: 3\r\n"
    "ST: urn:bambulab-com:device:3dprinter:1\r\n\r\n";

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s)
{
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Text from a stranger on the network: keep it short and plain before it reaches a page.
std::string plain(const std::string& s, std::size_t most)
{
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= most)
            break;
        if (c >= 0x20 && c != 0x7f)
            out.push_back(char(c));
    }
    return out;
}

} // namespace

bool PrintedFinder::parse(const std::string& notice, const std::string& sender, Printer& out)
{
    Printer     p;
    bool        ours = false;
    std::size_t pos  = 0;
    while (pos < notice.size()) {
        auto end = notice.find('\n', pos);
        if (end == std::string::npos)
            end = notice.size();
        const std::string line  = notice.substr(pos, end - pos);
        pos                     = end + 1;
        const auto        colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string key   = lower(trim(line.substr(0, colon)));
        const std::string value = trim(line.substr(colon + 1));
        if (key == "location")
            p.host = value;
        else if (key == "usn")
            p.serial = plain(value, 32);
        else if (key == "devmodel.bambu.com")
            p.model = plain(value, 32);
        else if (key == "devname.bambu.com")
            p.name = plain(value, 48);
        else if (key == "devconnect.bambu.com")
            p.lan_only = lower(value) == "lan";
        else if ((key == "nt" || key == "st") && lower(value).find("bambulab") != std::string::npos)
            ours = true;
    }
    if (!ours || p.serial.empty())
        return false;
    // The notice names the address; believe it only if it is one, else use where it came from.
    boost::system::error_code ec;
    asio::ip::make_address(p.host, ec);
    if (ec)
        p.host = sender;
    if (p.host.empty())
        return false;
    out = std::move(p);
    return true;
}

bool PrintedFinder::parse_creality(const std::string& answer, const std::string& host, Printer& out)
{
    const auto body = answer.find("\r\n\r\n");
    if (body == std::string::npos)
        return false;
    const auto from = answer.find('{', body), to = answer.rfind('}');
    if (from == std::string::npos || to == std::string::npos || to < from)
        return false;
    const auto j = nlohmann::json::parse(answer.substr(from, to - from + 1), nullptr, false);
    if (!j.is_object() || !j.contains("model") || !j["model"].is_string())
        return false;
    Printer p;
    p.host     = host;
    // Its own serial number from /info, so the account knows it whatever address the network gives it (Dec 13: it was
    // "creality-<address>", lost on a new address). Its network card's address when there is no serial; the address last.
    const auto field = [&j](const char* key) { return j.contains(key) && j[key].is_string() ? plain(j[key].get<std::string>(), 64) : std::string(); };
    const std::string sn = field("sn"), mac = field("mac");
    p.serial   = !sn.empty() ? sn : !mac.empty() ? "mac-" + mac : "creality-" + host;
    p.model    = plain(j["model"].get<std::string>(), 32);
    p.creality = true;
    if (p.model.empty())
        return false;
    out = std::move(p);
    return true;
}

class PrintedFinder::Impl : public std::enable_shared_from_this<PrintedFinder::Impl>
{
public:
    explicit Impl(Found found) : m_found(std::move(found)), m_work(asio::make_work_guard(m_io)), m_timer(m_io) {}

    void run() { m_thread = std::thread([this] { m_io.run(); }); }

    void shutdown()
    {
        asio::post(m_io, [this] {
            m_closing = true;
            close();
        });
        m_work.reset();
        if (m_thread.joinable())
            m_thread.join();
    }

    void listen(int seconds)
    {
        asio::post(m_io, [self = shared_from_this(), seconds] {
            if (self->m_sockets.empty())
                self->open();
            self->m_timer.expires_after(std::chrono::seconds(std::clamp(seconds, 1, 120)));
            self->m_timer.async_wait([self](const boost::system::error_code& ec) {
                if (!ec)
                    self->close();
            });
        });
    }

    void ask_creality()
    {
        asio::post(m_io, [self = shared_from_this()] {
            if (self->m_asking > 0 || self->m_closing)
                return;
            self->m_heard = false;
            // This computer's own address: the one it would use to reach the internet. Nothing is sent.
            boost::system::error_code ec;
            udp::socket               probe(self->m_io);
            probe.open(udp::v4(), ec);
            probe.connect(udp::endpoint(asio::ip::make_address_v4("8.8.8.8"), 53), ec);
            if (ec)
                return;
            const auto me = probe.local_endpoint(ec).address().to_v4();
            const auto b  = me.to_bytes();
            // Only a home network: never addresses out on the internet.
            const bool home = b[0] == 10 || (b[0] == 192 && b[1] == 168) || (b[0] == 172 && b[1] >= 16 && b[1] < 32);
            if (ec || !home)
                return;
            self->m_queue.clear();
            self->m_answered.clear();
            for (int i = 1; i < 255; ++i)
                if (i != b[3])
                    self->m_queue.push_back(asio::ip::address_v4({b[0], b[1], b[2], static_cast<unsigned char>(i)}));
            ++self->m_asking; // the knocking itself
            self->m_knock = std::make_shared<Knock>(self->m_io);
            self->m_knock->socket.open(udp::v4(), ec);
            self->hear_knock(self->m_knock);
            self->knock(self->m_knock, 0);
        });
    }

private:
    // One address being asked: first Creality's own port, then (if that answered) /info on port 80.
    struct Ask
    {
        explicit Ask(asio::io_context& io) : socket(io), timer(io) {}
        tcp::socket            socket;
        asio::steady_timer     timer;
        asio::ip::address_v4   at;
        std::string            request, answer;
        std::array<char, 1024> data{};
        bool                   over{false}, sweep{false};
    };

    // A small question to every address (which services do you have? the standard mDNS one, sent straight to
    // it). A K2 answers within a second, every time, where a plain sweep of connections loses it more often
    // than not: the computer is then busy looking for addresses nobody has.
    struct Knock
    {
        explicit Knock(asio::io_context& io) : socket(io), timer(io) {}
        udp::socket            socket;
        asio::steady_timer     timer;
        udp::endpoint          from;
        std::array<char, 1500> data{};
    };

    void knock(const std::shared_ptr<Knock>& k, std::size_t at)
    {
        static const std::string question = [] {
            std::string q("\0\0\0\0\0\1\0\0\0\0\0\0", 12);
            for (const char* part : {"_services", "_dns-sd", "_udp", "local"}) {
                q += static_cast<char>(std::char_traits<char>::length(part));
                q += part;
            }
            return q + std::string("\0\0\x0c\x80\x01", 5);
        }();
        if (m_closing)
            return knock_over(k);
        boost::system::error_code ec;
        const std::size_t         n = m_queue.size();
        // Three rounds, eight addresses at a time, with a breath between rounds.
        for (int i = 0; i < 8 && at < 3 * n; ++i, ++at) {
            k->socket.send_to(asio::buffer(question), udp::endpoint(m_queue[at % n], 5353), 0, ec);
            if ((at + 1) % n == 0) {
                ++at;
                break;
            }
        }
        const bool round_over = at % n == 0;
        k->timer.expires_after(std::chrono::milliseconds(round_over ? 800 : 20));
        k->timer.async_wait([self = shared_from_this(), k, at, n](const boost::system::error_code& ec2) {
            if (ec2)
                return;
            if (at < 3 * n)
                return self->knock(k, at);
            // Nobody who answered was a Creality: try the rest the slow way, one connection each.
            if (!self->m_heard)
                for (int i = 0; i < 16; ++i) {
                    ++self->m_asking;
                    self->ask_next();
                }
            self->knock_over(k);
        });
    }

    void knock_over(const std::shared_ptr<Knock>& k)
    {
        boost::system::error_code ignored;
        k->socket.close(ignored);
        m_knock.reset();
        --m_asking;
    }

    void hear_knock(const std::shared_ptr<Knock>& k)
    {
        k->socket.async_receive_from(asio::buffer(k->data), k->from, [self = shared_from_this(), k](const boost::system::error_code& ec, std::size_t) {
            if (ec == asio::error::operation_aborted || ec == asio::error::bad_descriptor || self->m_closing)
                return;
            // (Another error is a "nobody here" from some address: keep listening.)
            const auto at = k->from.address().is_v4() ? k->from.address().to_v4() : asio::ip::address_v4();
            if (!ec && std::find(self->m_queue.begin(), self->m_queue.end(), at) != self->m_queue.end() &&
                std::find(self->m_answered.begin(), self->m_answered.end(), at) == self->m_answered.end()) {
                self->m_answered.push_back(at);
                self->ask(at, 2500, false);
            }
            if (k->socket.is_open())
                self->hear_knock(k);
        });
    }

    void ask_next()
    {
        while (!m_queue.empty() && std::find(m_answered.begin(), m_answered.end(), m_queue.back()) != m_answered.end())
            m_queue.pop_back();
        if (m_queue.empty() || m_closing) {
            --m_asking;
            return;
        }
        const auto at = m_queue.back();
        m_queue.pop_back();
        ask(at, 1200, true);
    }

    // sweep: one of the slow way's connections, which goes on to the next address when it is done.
    void ask(const asio::ip::address_v4& at, int ms, bool sweep)
    {
        auto a   = std::make_shared<Ask>(m_io);
        a->at    = at;
        a->sweep = sweep;
        limit(a, ms);
        a->socket.async_connect(tcp::endpoint(a->at, 9999), [self = shared_from_this(), a](const boost::system::error_code& ec) {
            if (a->over)
                return;
            if (ec)
                return self->ask_done(a);
            boost::system::error_code ignored;
            a->socket.close(ignored);
            self->limit(a, 4000);
            a->socket.async_connect(tcp::endpoint(a->at, 80), [self, a](const boost::system::error_code& ec2) {
                if (a->over)
                    return;
                if (ec2)
                    return self->ask_done(a);
                a->request = "GET /info HTTP/1.1\r\nHost: " + a->at.to_string() + "\r\nConnection: close\r\n\r\n";
                asio::async_write(a->socket, asio::buffer(a->request), [self, a](const boost::system::error_code& ec3, std::size_t) {
                    if (a->over)
                        return;
                    if (ec3)
                        return self->ask_done(a);
                    self->ask_read(a);
                });
            });
        });
    }

    void ask_read(const std::shared_ptr<Ask>& a)
    {
        a->socket.async_read_some(asio::buffer(a->data), [self = shared_from_this(), a](const boost::system::error_code& ec, std::size_t n) {
            if (a->over)
                return;
            a->answer.append(a->data.data(), n);
            Printer p;
            if (parse_creality(a->answer, a->at.to_string(), p)) {
                self->m_heard = true;
                if (self->m_found)
                    self->m_found(p);
                return self->ask_done(a);
            }
            if (ec || a->answer.size() > 8192)
                return self->ask_done(a);
            self->ask_read(a);
        });
    }

    void limit(const std::shared_ptr<Ask>& a, int ms)
    {
        a->timer.expires_after(std::chrono::milliseconds(ms));
        a->timer.async_wait([self = shared_from_this(), a](const boost::system::error_code& ec) {
            if (!ec && !a->over)
                self->ask_done(a);
        });
    }

    void ask_done(const std::shared_ptr<Ask>& a)
    {
        a->over = true;
        boost::system::error_code ignored;
        a->timer.cancel();
        a->socket.close(ignored);
        if (a->sweep)
            ask_next();
    }

    struct Ear
    {
        explicit Ear(asio::io_context& io) : socket(io) {}
        udp::socket             socket;
        udp::endpoint           from;
        std::array<char, 2048>  data{};
    };

    void open()
    {
        boost::system::error_code ec;
        const auto                group = asio::ip::make_address_v4(GROUP, ec);
        for (unsigned short port : PORTS) {
            auto ear = std::make_shared<Ear>(m_io);
            ear->socket.open(udp::v4(), ec);
            if (ec)
                continue;
            // Other apps listen for the same notices; share the port with them.
            ear->socket.set_option(asio::socket_base::reuse_address(true), ec);
#if !defined(_WIN32) && defined(SO_REUSEPORT)
            const int on = 1;
            ::setsockopt(ear->socket.native_handle(), SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
#endif
            ear->socket.bind(udp::endpoint(udp::v4(), port), ec);
            if (ec) {
                BOOST_LOG_TRIVIAL(info) << "printed finder: port " << port << " is not free: " << ec.message();
                continue;
            }
            ear->socket.set_option(asio::ip::multicast::join_group(group), ec);
            ear->socket.set_option(asio::socket_base::broadcast(true), ec);
            m_sockets.push_back(ear);
            hear(ear);
            // Ask once, so a printer that has just spoken does not keep the user waiting.
            for (unsigned short to : PORTS)
                ear->socket.send_to(asio::buffer(SEARCH, std::char_traits<char>::length(SEARCH)), udp::endpoint(group, to), 0, ec);
        }
    }

    void close()
    {
        boost::system::error_code ec;
        m_timer.cancel();
        if (m_closing && m_knock) {
            m_knock->timer.cancel();
            m_knock->socket.close(ec);
        }
        for (auto& ear : m_sockets)
            ear->socket.close(ec);
        m_sockets.clear();
    }

    void hear(const std::shared_ptr<Ear>& ear)
    {
        ear->socket.async_receive_from(asio::buffer(ear->data), ear->from,
            [self = shared_from_this(), ear](const boost::system::error_code& ec, std::size_t size) {
                if (ec)
                    return; // closed
                Printer p;
                if (parse(std::string(ear->data.data(), size), ear->from.address().to_string(), p) && self->m_found)
                    self->m_found(p);
                self->hear(ear);
            });
    }

    Found                                                       m_found;
    asio::io_context                                            m_io;
    asio::executor_work_guard<asio::io_context::executor_type>  m_work;
    asio::steady_timer                                          m_timer;
    std::vector<std::shared_ptr<Ear>>                           m_sockets;
    std::thread                                                 m_thread;
    std::vector<asio::ip::address_v4>                           m_queue, m_answered; // ask_creality
    int                                                         m_asking{0};
    bool                                                        m_closing{false}, m_heard{false};
    std::shared_ptr<Knock>                                      m_knock;
};

PrintedFinder::PrintedFinder(Found found) : m_impl(std::make_shared<Impl>(std::move(found))) { m_impl->run(); }

PrintedFinder::~PrintedFinder() { m_impl->shutdown(); }

void PrintedFinder::listen(int seconds) { m_impl->listen(seconds); }

void PrintedFinder::ask_creality() { m_impl->ask_creality(); }

} // namespace Slic3r
