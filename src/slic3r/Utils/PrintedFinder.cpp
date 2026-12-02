#include "PrintedFinder.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/multicast.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/socket_base.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>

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

class PrintedFinder::Impl : public std::enable_shared_from_this<PrintedFinder::Impl>
{
public:
    explicit Impl(Found found) : m_found(std::move(found)), m_work(asio::make_work_guard(m_io)), m_timer(m_io) {}

    void run() { m_thread = std::thread([this] { m_io.run(); }); }

    void shutdown()
    {
        asio::post(m_io, [this] { close(); });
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

private:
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
};

PrintedFinder::PrintedFinder(Found found) : m_impl(std::make_shared<Impl>(std::move(found))) { m_impl->run(); }

PrintedFinder::~PrintedFinder() { m_impl->shutdown(); }

void PrintedFinder::listen(int seconds) { m_impl->listen(seconds); }

} // namespace Slic3r
