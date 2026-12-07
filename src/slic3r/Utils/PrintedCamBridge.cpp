#include "PrintedCamBridge.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <boost/asio.hpp>

namespace Slic3r {

namespace asio = boost::asio;
using udp      = asio::ip::udp;
using tcp      = asio::ip::tcp;
using error    = boost::system::error_code;

namespace {

std::atomic<int> g_up{0}, g_page{0}, g_other{0}, g_printer{0}, g_lost{0}; // the last bridge's count

constexpr int    CONNECT_SECONDS = 4;
constexpr int    QUIET_SECONDS   = 30;
constexpr size_t MOST_WAITING    = 400; // messages to the printer (small: checks and reports); more means it is stuck

class Bridge : public std::enable_shared_from_this<Bridge>
{
public:
    unsigned short open(const std::string& host, unsigned short port, const std::string& me)
    {
        error      ec;
        const auto there = asio::ip::make_address_v4(host, ec);
        if (ec)
            return 0;
        m_me = asio::ip::make_address_v4(me, ec);
        if (ec)
            return 0;
        m_udp.open(udp::v4(), ec);
        if (ec)
            return 0;
        m_udp.set_option(asio::socket_base::receive_buffer_size(1 << 20), ec);
        m_udp.set_option(asio::socket_base::send_buffer_size(1 << 20), ec);
        m_udp.bind({m_me, 0}, ec);
        if (ec)
            return 0;
        const unsigned short mine = m_udp.local_endpoint(ec).port();
        if (ec)
            return 0;
        auto self = shared_from_this();
        m_heard   = std::chrono::steady_clock::now();
        m_timer.expires_after(std::chrono::seconds(CONNECT_SECONDS));
        m_timer.async_wait([self](error e) { if (!e && !self->m_up) self->stop(); });
        m_tcp.async_connect({there, port}, [self](error e) {
            if (e) {
                g_up = -1;
                return self->stop();
            }
            error x;
            self->m_tcp.set_option(tcp::no_delay(true), x);
            self->m_up = true;
            g_up       = 1;
            self->watch();
            self->from_printer();
            self->to_printer();
        });
        from_page();
        std::thread([self] {
            try {
                self->m_io.run();
            } catch (...) {
            }
        }).detach();
        return mine;
    }

    void end()
    {
        // Held weakly: if it has ended by itself nothing runs this any more, and it must not keep the bridge alive.
        std::weak_ptr<Bridge> self = shared_from_this();
        asio::post(m_io, [self] {
            if (auto b = self.lock())
                b->stop();
        });
    }

private:
    void stop()
    {
        if (m_over)
            return;
        m_over = true;
        error ec;
        m_timer.cancel();
        m_tcp.close(ec);
        m_udp.close(ec);
    }

    void watch()
    {
        if (m_over)
            return;
        auto self = shared_from_this();
        m_timer.expires_after(std::chrono::seconds(5));
        m_timer.async_wait([self](error e) {
            if (e || self->m_over)
                return;
            if (std::chrono::steady_clock::now() - self->m_heard > std::chrono::seconds(QUIET_SECONDS))
                return self->stop();
            self->watch();
        });
    }

    void from_page()
    {
        auto self = shared_from_this();
        m_udp.async_receive_from(asio::buffer(m_in), m_from, [self](error e, size_t n) {
            if (self->m_over)
                return;
            // Only this computer; anything else on the network is ignored. (An error here belongs to one message, not to the socket.)
            if (!e && n > 0 && self->m_from.address() == self->m_me) {
                self->m_page  = self->m_from;
                ++g_page;
                self->m_heard = std::chrono::steady_clock::now();
                if (self->m_wait.size() < MOST_WAITING) {
                    std::vector<unsigned char> m(n + 2);
                    m[0] = static_cast<unsigned char>(n >> 8);
                    m[1] = static_cast<unsigned char>(n);
                    std::copy(self->m_in.begin(), self->m_in.begin() + n, m.begin() + 2);
                    self->m_wait.push_back(std::move(m));
                    self->to_printer();
                } else
                    return self->stop();
            }
            else if (!e)
                ++g_other;
            if (e == asio::error::operation_aborted || e == asio::error::bad_descriptor)
                return;
            self->from_page();
        });
    }

    void to_printer()
    {
        if (!m_up || m_busy || m_wait.empty() || m_over)
            return;
        m_busy    = true;
        auto self = shared_from_this();
        asio::async_write(m_tcp, asio::buffer(m_wait.front()), [self](error e, size_t) {
            self->m_busy = false;
            if (e)
                return self->stop();
            self->m_wait.pop_front();
            self->to_printer();
        });
    }

    void from_printer()
    {
        auto self = shared_from_this();
        asio::async_read(m_tcp, asio::buffer(m_head), [self](error e, size_t) {
            if (e)
                return self->stop();
            const size_t n = (size_t(self->m_head[0]) << 8) | self->m_head[1];
            if (n == 0)
                return self->from_printer();
            asio::async_read(self->m_tcp, asio::buffer(self->m_out.data(), n), [self](error x, size_t got) {
                if (x)
                    return self->stop();
                if (self->m_page.port() != 0) {
                    error ignored;
                    self->m_udp.send_to(asio::buffer(self->m_out.data(), got), self->m_page, 0, ignored);
                    ++(ignored ? g_lost : g_printer);
                }
                self->from_printer();
            });
        });
    }

    asio::io_context                        m_io{1};
    udp::socket                             m_udp{m_io};
    tcp::socket                             m_tcp{m_io};
    asio::steady_timer                      m_timer{m_io};
    asio::ip::address_v4                    m_me;
    udp::endpoint                           m_from, m_page;
    std::array<unsigned char, 65536>        m_in{}, m_out{};
    std::array<unsigned char, 2>            m_head{};
    std::deque<std::vector<unsigned char>>  m_wait;
    std::chrono::steady_clock::time_point   m_heard;
    bool                                    m_up{false}, m_busy{false}, m_over{false};
};

std::mutex              g_lock;
std::shared_ptr<Bridge> g_now;

} // namespace

unsigned short PrintedCamBridge::open(const std::string& host, unsigned short port, const std::string& me)
{
    close();
    g_up = g_page = g_other = g_printer = g_lost = 0;
    auto                 next = std::make_shared<Bridge>();
    const unsigned short mine = next->open(host, port, me);
    if (mine != 0) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_now = next;
    }
    return mine;
}

std::string PrintedCamBridge::said()
{
    return std::string(g_up > 0 ? "up" : g_up < 0 ? "refused" : "not up") + ", page " + std::to_string(g_page) + ", other " + std::to_string(g_other) + ", printer " +
           std::to_string(g_printer) + ", lost " + std::to_string(g_lost);
}

void PrintedCamBridge::close()
{
    std::shared_ptr<Bridge> old;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        old.swap(g_now);
    }
    if (old)
        old->end();
}

} // namespace Slic3r
