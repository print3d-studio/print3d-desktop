#include "PrintedCamera.hpp"
#include "PrintedK2Video.hpp"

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
#include <boost/system/error_code.hpp>
#include <boost/log/trivial.hpp>

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <ImageIO/ImageIO.h>
#include <VideoToolbox/VideoToolbox.h>
#else
#include <wx/image.h>
#include <wx/mstream.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}
#endif

namespace Slic3r {

namespace asio = boost::asio;
using tcp      = asio::ip::tcp;
using Bytes    = std::vector<unsigned char>;
using Clock    = std::chrono::steady_clock;

namespace {

const char* const CONNECTING = "Connecting To Camera";
const char* const LIVEVIEW   = " On the printer, check that LAN Mode Liveview is on.";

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

std::string md5(const std::string& s)
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int  len = 0;
    EVP_Digest(s.data(), s.size(), digest, &len, EVP_md5(), nullptr);
    return hex(digest, len);
}

Bytes base64(const std::string& s)
{
    Bytes out;
    int   bits = 0, have = 0;
    for (const char c : s) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else continue;
        bits = (bits << 6) | v;
        have += 6;
        if (have >= 8) {
            have -= 8;
            out.push_back(static_cast<unsigned char>((bits >> have) & 0xFF));
        }
    }
    return out;
}

std::string lower(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::vector<std::string> lines_of(const std::string& text)
{
    std::vector<std::string> out;
    size_t                   at = 0;
    while (at <= text.size()) {
        const size_t end = text.find("\r\n", at);
        if (end == std::string::npos) {
            out.push_back(text.substr(at));
            break;
        }
        out.push_back(text.substr(at, end - at));
        at = end + 2;
    }
    return out;
}

// name="value" inside a header line.
bool quoted(const std::string& text, const std::string& name, std::string& value)
{
    const size_t at = text.find(name + "=\"");
    if (at == std::string::npos)
        return false;
    const size_t from = at + name.size() + 2, close = text.find('"', from);
    if (close == std::string::npos)
        return false;
    value = text.substr(from, close - from);
    return true;
}

} // namespace

class PrintedCamera::Impl : public std::enable_shared_from_this<PrintedCamera::Impl>
{
public:
    Impl() : m_work(asio::make_work_guard(m_io)), m_watch(m_io), m_again(m_io), m_pace(m_io) {}

    void run() { m_io.run(); }

    void configure(std::string host, std::string code, std::string pin, std::function<void(const std::string&)> on_pin, bool pictures, bool k2 = false)
    {
        asio::post(m_io, [self = shared_from_this(), host = std::move(host), code = std::move(code), pin = std::move(pin),
                          on_pin = std::move(on_pin), pictures, k2]() mutable {
            self->stop(false);
            self->m_pictures = pictures;
            self->m_k2       = k2;
            self->m_host   = std::move(host);
            self->m_code   = std::move(code);
            self->m_pin    = std::move(pin);
            self->m_on_pin = std::move(on_pin);
            self->m_step   = Step::Idle;
        });
    }

    Frame frame()
    {
        asked();
        std::lock_guard<std::mutex> lock(m_mutex);
        return current();
    }

    void set_video(std::function<void(std::string, bool)> tap)
    {
        const bool on = static_cast<bool>(tap);
        {
            std::lock_guard<std::mutex> lock(m_tap_mutex);
            m_tap = std::move(tap);
        }
        if (on)
            asked();
    }

    Frame wait_newer(std::uint64_t number, int ms)
    {
        asked();
        std::unique_lock<std::mutex> lock(m_mutex);
        m_changed.wait_for(lock, std::chrono::milliseconds(ms), [&] { return m_number > number && m_jpeg; });
        return current();
    }

private:
    using Stream = asio::ssl::stream<tcp::socket>;
    enum class Step { Idle, Describe, Setup, Play, Streaming, Resting };

    // ---- what the askers see (m_mutex) ----
    Frame current() const
    {
        Frame f;
        f.number = m_number;
        f.note   = m_note;
        // The last picture stays up for 20 s: long enough to cover a camera being reconnected, which then looks
        // like a short freeze instead of "Connecting To Camera".
        if (m_jpeg && Clock::now() - m_jpeg_at < std::chrono::seconds(20))
            f.jpeg = m_jpeg;
        return f;
    }
    void say(const std::string& text)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_note = text;
    }
    void asked()
    {
        asio::post(m_io, [self = shared_from_this()] {
            self->m_last_ask = Clock::now();
            if (self->m_step == Step::Idle)
                self->start();
        });
    }

    std::string url() const { return "rtsps://" + m_host + ":322/streaming/live/1"; }

    // ---- connection ----
    void start()
    {
        if (m_host.empty() || (m_code.empty() && !m_k2)) {
            say("Connect A Printer First");
            return;
        }
        stop(true);
        say(CONNECTING);
        const int gen = m_generation;
        m_step = Step::Describe;
        m_cseq = 0;
        m_realm.clear(); m_nonce.clear(); m_session.clear(); m_track.clear();
        m_tried_auth = m_stranger = false;
        m_started_at = m_last_keep_alive = Clock::now();
        if (m_k2) {
            start_k2(gen);
            watch(gen);
            return;
        }

        m_ssl    = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_client);
        m_stream = std::make_shared<Stream>(m_io, *m_ssl);
        m_stream->set_verify_mode(asio::ssl::verify_peer);
        // The printer signs its own certificate, so it is checked against the one remembered
        // for its camera; the first one seen is kept once the camera has let us in.
        m_stream->set_verify_callback([self = shared_from_this(), gen](bool, asio::ssl::verify_context& ctx) {
            if (gen != self->m_generation)
                return false;
            X509_STORE_CTX* store = ctx.native_handle();
            if (X509_STORE_CTX_get_error_depth(store) != 0)
                return true;
            X509* cert = X509_STORE_CTX_get_current_cert(store);
            unsigned char digest[EVP_MAX_MD_SIZE];
            unsigned int  len = 0;
            if (cert == nullptr || X509_digest(cert, EVP_sha256(), digest, &len) != 1)
                return false;
            const std::string pin = hex(digest, len);
            if (self->m_pin.empty()) {
                self->m_seen_pin = pin;
                return true;
            }
            if (pin == self->m_pin)
                return true;
            self->m_stranger = true;
            return false;
        });

        m_resolver    = std::make_shared<tcp::resolver>(m_io);
        auto stream   = m_stream;
        auto resolver = m_resolver;
        resolver->async_resolve(m_host, m_pictures ? "6000" : "322",
            [self = shared_from_this(), gen, stream, resolver](const boost::system::error_code& ec, tcp::resolver::results_type results) {
                if (gen != self->m_generation)
                    return;
                if (ec) {
                    self->fail(std::string("Can't reach the printer's camera.") + LIVEVIEW);
                    return;
                }
                asio::async_connect(stream->lowest_layer(), results,
                    [self, gen, stream](const boost::system::error_code& ec, const tcp::endpoint&) {
                        if (gen != self->m_generation)
                            return;
                        if (ec) {
                            self->fail(std::string("Can't reach the printer's camera.") + LIVEVIEW);
                            return;
                        }
                        stream->async_handshake(asio::ssl::stream_base::client, [self, gen, stream](const boost::system::error_code& ec) {
                            if (gen != self->m_generation)
                                return;
                            if (ec) {
                                self->fail(self->m_stranger ?
                                    "The camera's identity has changed since the printer was set up. Forget the printer in Settings and add it again." :
                                    std::string("Can't reach the printer's camera.") + LIVEVIEW);
                                return;
                            }
                            if (self->m_pictures)
                                self->sign_in_for_pictures();
                            else
                                self->request("DESCRIBE", self->url(), "Accept: application/sdp\r\n");
                            self->read();
                        });
                    });
            });
        watch(gen);
    }

    // ---- a K2 ----
    void start_k2(int gen)
    {
        PrintedK2Video::Hooks hooks;
        hooks.packet = [self = shared_from_this(), gen](std::vector<unsigned char> p) {
            asio::post(self->m_io, [self, gen, p = std::move(p)] {
                if (gen != self->m_generation || p.size() < 12)
                    return;
                self->m_step = Step::Streaming;
                self->m_bytes_in += p.size();
                // Nothing is lost on the way, but the printer leaves some out when the Wi-Fi stalls. The picture then waits
                // for the next full one (they come once a second) instead of breaking up.
                const int seq = (static_cast<int>(p[2]) << 8) | p[3];
                if (self->m_seq >= 0 && seq != ((self->m_seq + 1) & 0xFFFF)) {
                    self->m_fragment.clear();
                    self->m_unit.clear();
                    self->m_saw_keyframe = false;
                }
                self->m_seq = seq;
                self->rtp(p.data(), p.size());
            });
        };
        hooks.ended = [self = shared_from_this(), gen](const std::string& why) {
            asio::post(self->m_io, [self, gen, why] {
                if (gen != self->m_generation)
                    return;
                if (self->m_step == Step::Streaming) { // it restarts its camera when a print starts: connect again, the last picture stays up
                    self->stop(false);
                    self->m_step = Step::Idle;
                } else
                    self->fail(why);
            });
        };
        m_seq      = -1;
        m_k2_video = PrintedK2Video::start(m_host, std::move(hooks));
    }

    // Pictures arrive unevenly (10 to 140 ms apart for an average of 67). They wait in a short line and leave it at the
    // average pace. The times a K2 writes on its video are no use for this: they run about twenty times too fast
    // (measured 2026-12-07). A picture in line is always shown unless the line has grown long, so this can never starve.
    void pace(std::string jpeg)
    {
        const auto   now = Clock::now();
        const double gap = std::chrono::duration<double, std::milli>(now - m_last_in).count();
        m_last_in = now;
        if (gap < 500)
            m_every += (gap - m_every) * 0.04;
        m_waiting.push_back(std::move(jpeg));
        // A K2 sends about 15 a second and every one is shown. A Bambu camera sends about 30, in clumps: shown at
        // that rate the picture stuttered on Windows, while the K2's 15 looked right (Ian, Dec 11). The Mac shows
        // a Bambu camera at about 15. So a Bambu camera is shown at an even 20 at most and the line stays short.
        while (m_waiting.size() > (m_k2 ? 6u : 3u)) // far behind: skip ahead
            m_waiting.pop_front();
        if (!m_pacing) {
            m_pacing = true;
#ifdef __APPLE__
            show_next(120);
#else
            // After a gap, start again one picture's time later, so a second picture is usually in line by
            // then: shown at once, every lull in the Wi-Fi left a 120 ms freeze behind it (Ian, Dec 11).
            show_next(std::max(30.0, std::min(150.0, m_every)));
#endif
        }
    }
    void show_next(double ms)
    {
        m_pace.expires_after(std::chrono::microseconds(static_cast<long long>(ms * 1000)));
        m_pace.async_wait([self = shared_from_this(), gen = m_generation](const boost::system::error_code& ec) {
            if (ec || gen != self->m_generation)
                return;
            if (self->m_waiting.empty()) {
                self->m_pacing = false;
                return;
            }
            self->publish(std::move(self->m_waiting.front()));
            self->m_waiting.pop_front();
            if (!self->m_k2) { // a Bambu camera: an even 20 a second at most, always the newest picture (see pace)
                while (self->m_waiting.size() > 1)
                    self->m_waiting.pop_front();
                self->show_next(std::max(50.0, std::min(150.0, self->m_every)) * (self->m_waiting.empty() ? 1.15 : 1.0));
                return;
            }
            const size_t left = self->m_waiting.size();
            self->show_next(std::max(15.0, std::min(150.0, self->m_every)) * (left > 3 ? 0.7 : left > 2 ? 0.9 : left == 0 ? 1.15 : 1.0));
        });
    }

    void watch(int gen)
    {
        m_watch.expires_after(std::chrono::seconds(2));
        m_watch.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (ec || gen != self->m_generation)
                return;
            const auto now = Clock::now();
            if (now - self->m_last_ask > std::chrono::seconds(6)) {
                self->stop(false);
                self->m_step = Step::Idle;
                return;
            }
            if (self->m_step != Step::Streaming && now - self->m_started_at > std::chrono::seconds(self->m_k2 ? 40 : 15)) { // a K2 can take 20 s to start
                self->fail(std::string("The camera did not answer.") + (self->m_k2 ? "" : LIVEVIEW));
                return;
            }
            // Connected but no pictures: the camera has stalled (Wi-Fi, or the printer restarting its camera). Connect
            // again at once instead of waiting on a connection that may never send another picture.
            if (self->m_step == Step::Streaming) {
                if (self->m_streaming_at < self->m_started_at)
                    self->m_streaming_at = now;
                const auto since = std::max(self->m_streaming_at, self->m_last_picture);
                // A K2 can go silent for minutes on a live connection: reconnected after 8 s. A Bambu camera also stops
                // its video now and then on a live connection during a print and does not start it again by itself
                // (Windows, Dec 11, 2:22am: silent 30 s, then back at full rate 4 s after a reconnect): after 6 s.
                // The last picture stays up meanwhile (see frame()), so it looks like a short freeze.
                if (now - since > std::chrono::seconds(self->m_k2 ? 8 : 6)) {
                    self->fail("The camera stopped sending pictures.", true);
                    return;
                }
            }
            if (!self->m_pictures && !self->m_k2 && self->m_step == Step::Streaming && now - self->m_last_keep_alive > std::chrono::seconds(self->m_keep_alive_every)) {
                self->m_last_keep_alive = now;
                self->request("GET_PARAMETER", self->url(), "");
            }
            self->watch(gen);
        });
    }

    void stop(bool keep_note)
    {
        if (m_k2_video) {
            m_k2_video->stop();
            m_k2_video.reset();
        }
        m_pace.cancel();
        m_waiting.clear();
        m_pacing = false;
        // Say goodbye before hanging up. Closing at once (as this did) lost the TEARDOWN, and the printer went on
        // sending video into the dead connection until its own timeout: after a Wi-Fi hiccup the new connection
        // shared the camera with that ghost, starved, dropped, left another ghost, and so on (Windows, Dec 11).
        // The old connection now closes only once the goodbye has gone, or after a second at most.
        if (m_step == Step::Streaming && !m_pictures && !m_k2 && m_stream && !m_writing) {
            auto old   = m_stream;
            auto ctx   = m_ssl;
            auto text  = std::make_shared<std::string>(rtsp_text("TEARDOWN", url(), ""));
            auto timer = std::make_shared<asio::steady_timer>(m_io, std::chrono::seconds(1));
            auto close = [old, ctx, timer] {
                timer->cancel();
                boost::system::error_code ec;
                old->lowest_layer().close(ec);
            };
            asio::async_write(*old, asio::buffer(*text), [text, close](const boost::system::error_code&, size_t) { close(); });
            timer->async_wait([close](const boost::system::error_code& ec) {
                if (!ec)
                    close();
            });
            m_stream.reset(); // closed by the goodbye above, not below
        }
        ++m_generation;
        m_watch.cancel();
        m_again.cancel();
        if (m_stream) {
            boost::system::error_code ec;
            m_stream->lowest_layer().close(ec);
            m_stream.reset();
        }
        m_resolver.reset();
        m_buf.clear();
        m_out.clear();
        m_writing = false;
        m_fragment.clear();
        m_unit.clear();
        m_saw_keyframe = false;
        m_sps.clear();
        m_pps.clear();
        close_decoder();
        if (!keep_note)
            say(CONNECTING);
    }

    // Stops, leaves the reason for whoever is watching, and waits a little before the next
    // try so a dead camera is not hammered. A camera that was streaming and dropped (soft) keeps
    // its last picture up and is tried again after one second: it is usually back at once.
    void fail(const std::string& message, bool soft = false)
    {
        BOOST_LOG_TRIVIAL(info) << "printed camera: " << message;
        stop(true);
        if (soft)
            say(CONNECTING);
        else {
            say(message);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jpeg.reset();
        }
        m_step = Step::Resting;
        const int gen = m_generation;
        m_again.expires_after(std::chrono::seconds(soft ? 1 : 5));
        m_again.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (!ec && gen == self->m_generation)
                self->m_step = Step::Idle;
        });
    }

    void read()
    {
        auto      stream = m_stream;
        const int gen    = m_generation;
        if (!stream)
            return;
        stream->async_read_some(asio::buffer(m_chunk), [self = shared_from_this(), gen, stream](const boost::system::error_code& ec, size_t n) {
            if (gen != self->m_generation)
                return;
            if (ec) {
                self->fail("The camera connection dropped.", self->m_step == Step::Streaming);
                return;
            }
            self->m_bytes_in += n;
            self->m_buf.insert(self->m_buf.end(), self->m_chunk.begin(), self->m_chunk.begin() + n);
            self->drain();
            if (gen != self->m_generation)
                return;
            if (self->m_buf.size() > 8000000) {
                self->fail("The camera sent something PRINT3D could not read.");
                return;
            }
            self->read();
        });
    }

    void write_next()
    {
        if (m_writing || m_out.empty() || !m_stream)
            return;
        m_writing        = true;
        auto      stream = m_stream;
        const int gen    = m_generation;
        auto      text   = std::make_shared<std::string>(std::move(m_out.front()));
        m_out.erase(m_out.begin());
        asio::async_write(*stream, asio::buffer(*text), [self = shared_from_this(), gen, stream, text](const boost::system::error_code& ec, size_t) {
            if (gen != self->m_generation)
                return;
            self->m_writing = false;
            if (!ec)
                self->write_next();
        });
    }

    // ---- RTSP ----
    void request(const std::string& method, const std::string& target, const std::string& extra)
    {
        if (!m_stream)
            return;
        m_out.push_back(rtsp_text(method, target, extra));
        write_next();
    }
    std::string rtsp_text(const std::string& method, const std::string& target, const std::string& extra)
    {
        std::string text = method + " " + target + " RTSP/1.0\r\nCSeq: " + std::to_string(++m_cseq) + "\r\nUser-Agent: printed\r\n";
        if (!m_nonce.empty()) {
            const std::string response = md5(md5("bblp:" + m_realm + ":" + m_code) + ":" + m_nonce + ":" + md5(method + ":" + target));
            text += "Authorization: Digest username=\"bblp\", realm=\"" + m_realm + "\", nonce=\"" + m_nonce + "\", uri=\"" + target +
                    "\", response=\"" + response + "\"\r\n";
        }
        if (!m_session.empty())
            text += "Session: " + m_session + "\r\n";
        text += extra + "\r\n";
        return text;
    }

    // ---- the smaller printers (A1, A1 mini, P1): a run of JPEG pictures on port 6000 ----
    // Sign-in is one fixed 80-byte message: two numbers, then the user name and the access
    // code, each in a 32-byte field.
    void sign_in_for_pictures()
    {
        std::string text(80, '\0');
        text[0] = 0x40;
        text[5] = 0x30;
        const std::string user = "bblp";
        std::copy(user.begin(), user.end(), text.begin() + 16);
        std::copy(m_code.begin(), m_code.begin() + std::min<size_t>(m_code.size(), 32), text.begin() + 48);
        m_step = Step::Play;
        m_out.push_back(std::move(text));
        write_next();
    }

    // Each picture arrives behind a 16-byte header whose first four bytes are its length.
    void drain_pictures()
    {
        size_t at = 0;
        while (m_buf.size() - at >= 16) {
            const size_t len = static_cast<size_t>(m_buf[at]) | (static_cast<size_t>(m_buf[at + 1]) << 8) |
                               (static_cast<size_t>(m_buf[at + 2]) << 16) | (static_cast<size_t>(m_buf[at + 3]) << 24);
            if (len < 4 || len > 6000000) {
                fail("The camera sent something PRINT3D could not read.");
                return;
            }
            if (m_buf.size() - at < 16 + len)
                break;
            const unsigned char* data = m_buf.data() + at + 16;
            if (data[0] == 0xFF && data[1] == 0xD8) {
                if (m_step != Step::Streaming) {
                    m_step = Step::Streaming;
                    if (m_pin.empty() && !m_seen_pin.empty()) {
                        m_pin = m_seen_pin;
                        if (m_on_pin)
                            m_on_pin(m_pin);
                    }
                }
                publish(std::string(reinterpret_cast<const char*>(data), len));
            }
            at += 16 + len;
        }
        if (at > 0)
            m_buf.erase(m_buf.begin(), m_buf.begin() + at);
    }

    void drain()
    {
        if (m_pictures) {
            drain_pictures();
            return;
        }
        size_t    at  = 0;
        const int gen = m_generation;
        while (at < m_buf.size()) {
            if (m_buf[at] == 0x24) { // a video packet: '$', channel, two length bytes
                if (m_buf.size() - at < 4)
                    break;
                const size_t len = (static_cast<size_t>(m_buf[at + 2]) << 8) | m_buf[at + 3];
                if (m_buf.size() - at < 4 + len)
                    break;
                if (m_buf[at + 1] == 0)
                    rtp(m_buf.data() + at + 4, len);
                at += 4 + len;
            } else if (m_buf.size() - at >= 4 && m_buf[at] == 'R' && m_buf[at + 1] == 'T' && m_buf[at + 2] == 'S' && m_buf[at + 3] == 'P') {
                size_t end = std::string::npos;
                for (size_t i = at; i + 3 < m_buf.size(); ++i)
                    if (m_buf[i] == 13 && m_buf[i + 1] == 10 && m_buf[i + 2] == 13 && m_buf[i + 3] == 10) {
                        end = i;
                        break;
                    }
                if (end == std::string::npos)
                    break;
                const std::string head(m_buf.begin() + at, m_buf.begin() + end);
                size_t            length = 0;
                for (const std::string& line : lines_of(head))
                    if (lower(line).rfind("content-length:", 0) == 0)
                        length = static_cast<size_t>(std::max(0, std::atoi(line.c_str() + 15)));
                if (m_buf.size() < end + 4 + length)
                    break;
                const std::string body(m_buf.begin() + end + 4, m_buf.begin() + end + 4 + length);
                at = end + 4 + length;
                answer(head, body);
                if (gen != m_generation)
                    return;
            } else if (m_buf.size() - at < 4) {
                break;
            } else {
                ++at; // out of step; move on until a packet or reply starts
            }
        }
        if (at > 0)
            m_buf.erase(m_buf.begin(), m_buf.begin() + std::min(at, m_buf.size()));
    }

    void answer(const std::string& head, const std::string& body)
    {
        const std::vector<std::string> lines = lines_of(head);
        int                            status = 0;
        if (!lines.empty()) {
            const size_t sp = lines[0].find(' ');
            if (sp != std::string::npos)
                status = std::atoi(lines[0].c_str() + sp + 1);
        }
        switch (m_step) {
        case Step::Describe: {
            if (status == 401) {
                std::string auth, realm, nonce;
                for (const std::string& line : lines)
                    if (lower(line).rfind("www-authenticate: digest", 0) == 0)
                        auth = line;
                if (m_tried_auth || auth.empty() || !quoted(auth, "realm", realm) || !quoted(auth, "nonce", nonce)) {
                    fail("The printer did not accept the access code for the camera.");
                    return;
                }
                m_tried_auth = true;
                m_realm      = realm;
                m_nonce      = nonce;
                request("DESCRIBE", url(), "Accept: application/sdp\r\n");
                return;
            }
            if (status != 200) {
                fail("The camera is not available (code " + std::to_string(status) + ")." + LIVEVIEW);
                return;
            }
            if (body.find("H264") == std::string::npos) {
                fail("This printer's camera sends a kind of video PRINT3D can't show yet.");
                return;
            }
            // The camera let us in: this is the certificate to expect from now on.
            if (m_pin.empty() && !m_seen_pin.empty()) {
                m_pin = m_seen_pin;
                if (m_on_pin)
                    m_on_pin(m_pin);
            }
            std::string  control = "track1";
            const size_t video   = body.find("m=video");
            if (video != std::string::npos)
                for (const std::string& line : lines_of(body.substr(video)))
                    if (line.rfind("a=control:", 0) == 0) {
                        control = line.substr(10);
                        break;
                    }
            const size_t sets = body.find("sprop-parameter-sets=");
            if (sets != std::string::npos) {
                const size_t      from = sets + 21, end = body.find_first_of(";\r\n", from);
                const std::string both = body.substr(from, end == std::string::npos ? std::string::npos : end - from);
                const size_t      comma = both.find(',');
                if (comma != std::string::npos) {
                    const size_t second_end = both.find(',', comma + 1);
                    m_sps = base64(both.substr(0, comma));
                    m_pps = base64(both.substr(comma + 1, second_end == std::string::npos ? std::string::npos : second_end - comma - 1));
                }
            }
            m_track = control.rfind("rtsp", 0) == 0 ? control : url() + "/" + control;
            m_step  = Step::Setup;
            request("SETUP", m_track, "Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n");
            break;
        }
        case Step::Setup: {
            if (status != 200) {
                fail("The camera refused to start (code " + std::to_string(status) + ").");
                return;
            }
            for (const std::string& line : lines)
                if (lower(line).rfind("session:", 0) == 0) {
                    std::string  v    = line.substr(8);
                    const size_t semi = v.find(';');
                    // "timeout=N": the camera ends a session it has not heard from in N seconds. Keep it alive at half that.
                    const size_t t = lower(v).find("timeout=");
                    if (t != std::string::npos) {
                        const int secs = std::atoi(v.c_str() + t + 8);
                        if (secs > 0)
                            m_keep_alive_every = std::max(4, std::min(25, secs / 2));
                    }
                    if (semi != std::string::npos)
                        v.erase(semi);
                    v.erase(0, v.find_first_not_of(" \t"));
                    v.erase(v.find_last_not_of(" \t") + 1);
                    m_session = v;
                }
            m_step = Step::Play;
            request("PLAY", url(), "Range: npt=0.000-\r\n");
            break;
        }
        case Step::Play:
            if (status != 200) {
                fail("The camera refused to play (code " + std::to_string(status) + ").");
                return;
            }
            m_step            = Step::Streaming;
            m_last_keep_alive = Clock::now();
            break;
        default:
            break;
        }
    }

    // ---- video ----
    void rtp(const unsigned char* p, size_t n)
    {
        if (n <= 12)
            return;
        size_t off = 12 + 4 * static_cast<size_t>(p[0] & 0x0F);
        if (p[0] & 0x10) {
            if (n < off + 4)
                return;
            off += 4 + 4 * ((static_cast<size_t>(p[off + 2]) << 8) | p[off + 3]);
        }
        if (n <= off)
            return;
        const bool          marker = (p[1] & 0x80) != 0;
        const unsigned char kind   = p[off] & 0x1F;
        m_stamp = (static_cast<uint32_t>(p[4]) << 24) | (static_cast<uint32_t>(p[5]) << 16) | (static_cast<uint32_t>(p[6]) << 8) | p[7];
        if (kind >= 1 && kind <= 23) {
            nal(Bytes(p + off, p + n));
        } else if (kind == 24) { // several small units in one packet
            size_t i = off + 1;
            while (i + 2 <= n) {
                const size_t len = (static_cast<size_t>(p[i]) << 8) | p[i + 1];
                i += 2;
                if (len == 0 || i + len > n)
                    break;
                nal(Bytes(p + i, p + i + len));
                i += len;
            }
        } else if (kind == 28 && n > off + 2) { // one large unit split across packets
            const unsigned char fu = p[off + 1];
            if (fu & 0x80) {
                m_fragment.clear();
                m_fragment.push_back(static_cast<unsigned char>((p[off] & 0xE0) | (fu & 0x1F)));
            }
            if (!m_fragment.empty()) {
                m_fragment.insert(m_fragment.end(), p + off + 2, p + n);
                if (m_fragment.size() > 4000000)
                    m_fragment.clear();
                if (fu & 0x40) {
                    nal(m_fragment);
                    m_fragment.clear();
                }
            }
        }
        if (marker)
            picture();
    }

    void nal(const Bytes& unit)
    {
        if (unit.empty())
            return;
        switch (unit[0] & 0x1F) {
        case 7: if (unit != m_sps) { m_sps = unit; close_decoder(); } break;
        case 8: if (unit != m_pps) { m_pps = unit; close_decoder(); } break;
        case 5: m_saw_keyframe = true; m_unit.push_back(unit); break;
        case 1: if (m_saw_keyframe) m_unit.push_back(unit); break;
        default: break;
        }
    }

    void publish(std::string jpeg)
    {
        // How evenly pictures are shown: the longest wait between two, and how many waits passed 150 ms
        // (logged with the camera's other numbers every ten seconds).
        if (m_last_picture != Clock::time_point{}) {
            const int gap = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - m_last_picture).count());
            if (gap < 5000) {
                if (gap > m_stat_gap_max)
                    m_stat_gap_max = gap;
                if (gap > 150)
                    ++m_stat_gap_long;
            }
        }
        m_last_picture = Clock::now();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jpeg    = std::make_shared<const std::string>(std::move(jpeg));
            m_jpeg_at = Clock::now();
            ++m_number;
        }
        m_changed.notify_all();
    }

#ifdef __APPLE__
    static void decoded(void* self_ptr, void* wanted, OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime)
    {
        if (wanted == nullptr || status != noErr || image == nullptr)
            return;
        auto*      self = static_cast<Impl*>(self_ptr);
        CGImageRef cg   = nullptr;
        if (VTCreateCGImageFromCVPixelBuffer(image, nullptr, &cg) != noErr || cg == nullptr)
            return;
        CFMutableDataRef      data = CFDataCreateMutable(kCFAllocatorDefault, 0);
        CGImageDestinationRef dest = data != nullptr ? CGImageDestinationCreateWithData(data, CFSTR("public.jpeg"), 1, nullptr) : nullptr;
        if (dest != nullptr) {
            const float       q       = 0.6f;
            CFNumberRef       quality = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &q);
            const void*       keys[]  = {kCGImageDestinationLossyCompressionQuality};
            const void*       vals[]  = {quality};
            CFDictionaryRef   props   = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            CGImageDestinationAddImage(dest, cg, props);
            if (CGImageDestinationFinalize(dest)) {
                std::string jpeg(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), static_cast<size_t>(CFDataGetLength(data)));
                if (self->m_k2)
                    self->pace(std::move(jpeg));
                else
                    self->publish(std::move(jpeg));
            }
            CFRelease(props);
            CFRelease(quality);
            CFRelease(dest);
        }
        if (data != nullptr)
            CFRelease(data);
        CGImageRelease(cg);
    }

    void close_decoder()
    {
        if (m_decoder != nullptr) {
            VTDecompressionSessionInvalidate(m_decoder);
            CFRelease(m_decoder);
            m_decoder = nullptr;
        }
        if (m_format != nullptr) {
            CFRelease(m_format);
            m_format = nullptr;
        }
    }

    // One whole picture has arrived: decode it (every one, each builds on the last) and turn
    // about fifteen a second into JPEGs.
    void picture()
    {
        if (m_unit.empty())
            return;
        std::vector<Bytes> nals;
        nals.swap(m_unit);
        if (m_sps.empty() || m_pps.empty())
            return;
        bool has_key = false;
        for (const Bytes& n : nals)
            has_key = has_key || (n[0] & 0x1F) == 5;
        tap(nals, has_key);

        if (m_format == nullptr) {
            const uint8_t* sets[]  = {m_sps.data(), m_pps.data()};
            const size_t   sizes[] = {m_sps.size(), m_pps.size()};
            if (CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, 2, sets, sizes, 4, &m_format) != noErr || m_format == nullptr) {
                m_format = nullptr;
                return;
            }
        }
        if (m_decoder == nullptr) {
            if (!has_key)
                return;
            // Ask for pictures no wider than 1280: quicker to make and to show.
            const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(m_format);
            int                     w = dim.width, h = dim.height;
            if (w > 1280 && h > 0) {
                h = static_cast<int>(static_cast<double>(h) * 1280.0 / w) & ~1;
                w = 1280;
            }
            const int   pixel   = kCVPixelFormatType_32BGRA;
            CFNumberRef n_pixel = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &pixel);
            CFNumberRef n_w     = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &w);
            CFNumberRef n_h     = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &h);
            const void* keys[]  = {kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey};
            const void* vals[]  = {n_pixel, n_w, n_h};
            CFDictionaryRef want = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            VTDecompressionOutputCallbackRecord callback = {&Impl::decoded, this};
            const OSStatus made = VTDecompressionSessionCreate(kCFAllocatorDefault, m_format, nullptr, want, &callback, &m_decoder);
            CFRelease(want);
            CFRelease(n_pixel);
            CFRelease(n_w);
            CFRelease(n_h);
            if (made != noErr || m_decoder == nullptr) {
                m_decoder = nullptr;
                return;
            }
        }

        size_t total = 0;
        for (const Bytes& n : nals)
            total += n.size() + 4;
        CMBlockBufferRef block = nullptr;
        if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, total, kCFAllocatorDefault, nullptr, 0, total, 0, &block) != kCMBlockBufferNoErr ||
            block == nullptr)
            return;
        size_t at = 0;
        bool   ok = true;
        for (const Bytes& n : nals) {
            const unsigned char len[4] = {static_cast<unsigned char>(n.size() >> 24), static_cast<unsigned char>(n.size() >> 16),
                                          static_cast<unsigned char>(n.size() >> 8), static_cast<unsigned char>(n.size())};
            ok = ok && CMBlockBufferReplaceDataBytes(len, block, at, 4) == kCMBlockBufferNoErr &&
                 CMBlockBufferReplaceDataBytes(n.data(), block, at + 4, n.size()) == kCMBlockBufferNoErr;
            at += 4 + n.size();
        }
        CMSampleBufferRef sample = nullptr;
        if (ok && CMSampleBufferCreateReady(kCFAllocatorDefault, block, m_format, 1, 0, nullptr, 1, &total, &sample) == noErr && sample != nullptr) {
            const auto now    = Clock::now();
            const bool wanted = m_k2 || now - m_last_encode >= std::chrono::milliseconds(60); // a K2 sends about fifteen a second, in clumps
            if (wanted)
                m_last_encode = now;
            // No asynchronous flag: the callback has run by the time this returns.
            const OSStatus status = VTDecompressionSessionDecodeFrame(m_decoder, sample, 0, wanted ? this : nullptr, nullptr);
            CFRelease(sample);
            if (status != noErr) { // the decoder lost its place; it starts again at the next full picture
                VTDecompressionSessionInvalidate(m_decoder);
                CFRelease(m_decoder);
                m_decoder = nullptr;
            }
        }
        CFRelease(block);
    }

    CMVideoFormatDescriptionRef m_format{nullptr};
    VTDecompressionSessionRef   m_decoder{nullptr};
#else
    // Windows and Linux: FFmpeg decodes the H.264 (the Mac uses VideoToolbox above), wxWidgets makes the JPEG.
    // The camera's own thread reads and decodes every picture; a second thread makes the JPEGs, always from the
    // newest decoded picture, so a slow JPEG never holds up the reading (a camera that is not read in time drops
    // the connection, and the video stutters).
    void close_decoder()
    {
        if (m_frame != nullptr)
            av_frame_free(&m_frame);
        if (m_packet != nullptr)
            av_packet_free(&m_packet);
        if (m_codec != nullptr)
            avcodec_free_context(&m_codec);
        std::lock_guard<std::mutex> lock(m_enc_mutex);
        for (AVFrame* f : m_enc_line)
            av_frame_free(&f);
        m_enc_line.clear();
    }

    bool open_decoder()
    {
        const AVCodec* h264 = avcodec_find_decoder(AV_CODEC_ID_H264);
        if (h264 == nullptr)
            return false;
        m_codec = avcodec_alloc_context3(h264);
        if (m_codec != nullptr) {
            m_codec->flags |= AV_CODEC_FLAG_LOW_DELAY; // each picture out as soon as it is decoded, none held back
            m_codec->thread_count = 2;
            m_codec->thread_type  = FF_THREAD_SLICE; // slice threads add no delay; frame threads would
        }
        m_frame  = av_frame_alloc();
        m_packet = av_packet_alloc();
        if (m_codec == nullptr || m_frame == nullptr || m_packet == nullptr || avcodec_open2(m_codec, h264, nullptr) < 0) {
            close_decoder();
            return false;
        }
        if (!m_enc_started) {
            m_enc_started = true;
            // Never joined: like the camera itself, it lives as long as the app.
            std::thread([self = shared_from_this()] { self->encode_loop(); }).detach();
        }
        return true;
    }

    void encode_loop()
    {
        for (;;) {
            AVFrame* f = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_enc_mutex);
                m_enc_wake.wait(lock, [this] { return !m_enc_line.empty(); });
                f = m_enc_line.front();
                m_enc_line.pop_front();
            }
            const auto  t0   = Clock::now();
            std::string jpeg = to_jpeg(f);
            av_frame_free(&f);
            if (jpeg.empty())
                continue;
            m_stat_encode_us += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();
            ++m_stat_shown;
            // Every camera's pictures go through the short line that sends them on at an even pace: over Wi-Fi they
            // arrive in clumps, and shown as they come they stutter. The line belongs to the camera's own thread.
            asio::post(m_io, [self = shared_from_this(), jpeg = std::move(jpeg)]() mutable { self->pace(std::move(jpeg)); });
        }
    }

    std::string to_jpeg(const AVFrame* f)
    {
        // No wider than 1280, like the Mac: quicker to make and to show.
        int w = f->width, h = f->height;
        if (w <= 0 || h <= 0)
            return {};
        if (w > 1280) {
            h = static_cast<int>(static_cast<double>(h) * 1280.0 / w) & ~1;
            w = 1280;
        }
        m_sws = sws_getCachedContext(m_sws, f->width, f->height, static_cast<AVPixelFormat>(f->format), w, h, AV_PIX_FMT_RGB24, SWS_BILINEAR,
                                     nullptr, nullptr, nullptr);
        if (m_sws == nullptr)
            return {};
        wxImage  img(w, h, false);
        uint8_t* dst[4]    = {img.GetData(), nullptr, nullptr, nullptr};
        int      stride[4] = {w * 3, 0, 0, 0};
        if (sws_scale(m_sws, f->data, f->linesize, 0, f->height, dst, stride) != h)
            return {};
        img.SetOption(wxIMAGE_OPTION_QUALITY, 60);
        wxMemoryOutputStream out;
        if (!img.SaveFile(out, wxBITMAP_TYPE_JPEG))
            return {};
        std::string jpeg(static_cast<size_t>(out.GetLength()), '\0');
        out.CopyTo(jpeg.data(), jpeg.size());
        return jpeg;
    }

    // One whole picture has arrived: decode it (every one, each builds on the last) and hand
    // about fifteen a second to the JPEG thread.
    void picture()
    {
        if (m_unit.empty())
            return;
        std::vector<Bytes> nals;
        nals.swap(m_unit);
        if (m_sps.empty() || m_pps.empty())
            return;
        bool has_key = false;
        for (const Bytes& n : nals)
            has_key = has_key || (n[0] & 0x1F) == 5;
        tap(nals, has_key);

        if (m_codec == nullptr) {
            if (!has_key || !open_decoder())
                return;
        }
        // Annex B: each unit after a start code, the parameter sets in front of a full picture.
        static const unsigned char start_code[4] = {0, 0, 0, 1};
        Bytes stream;
        auto  put = [&](const Bytes& n) {
            stream.insert(stream.end(), start_code, start_code + 4);
            stream.insert(stream.end(), n.begin(), n.end());
        };
        if (has_key) {
            put(m_sps);
            put(m_pps);
        }
        for (const Bytes& n : nals)
            put(n);
        stream.resize(stream.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);

        const auto t0 = Clock::now();
        av_packet_unref(m_packet);
        m_packet->data = stream.data();
        m_packet->size = static_cast<int>(stream.size() - AV_INPUT_BUFFER_PADDING_SIZE);
        const int sent = avcodec_send_packet(m_codec, m_packet);
        m_packet->data = nullptr;
        m_packet->size = 0;
        if (sent < 0) { // the decoder lost its place; it starts again at the next full picture
            close_decoder();
            return;
        }
        while (avcodec_receive_frame(m_codec, m_frame) == 0) {
            ++m_stat_in;
            // Every picture is shown: one takes a few milliseconds here (measured on Windows, Dec 10: 2 ms to decode,
            // 6 ms to make the JPEG). They arrive in bursts a few milliseconds apart, so keeping only one every so many
            // milliseconds showed ten a second of the camera's thirty. The pace line spreads them out again.
            if (AVFrame* copy = av_frame_alloc()) {
                av_frame_move_ref(copy, m_frame);
                {
                    std::lock_guard<std::mutex> lock(m_enc_mutex);
                    m_enc_line.push_back(copy);
                    while (m_enc_line.size() > 8) { // far behind: drop the oldest
                        av_frame_free(&m_enc_line.front());
                        m_enc_line.pop_front();
                        ++m_stat_skipped;
                    }
                }
                m_enc_wake.notify_one();
            }
            av_frame_unref(m_frame);
        }
        m_stat_decode_ms += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        // How the video keeps up, every ten seconds while it runs.
        if (now_minus(m_stat_since) >= 10.0) {
            const double secs = now_minus(m_stat_since);
            const int    in = m_stat_in, shown = m_stat_shown;
            BOOST_LOG_TRIVIAL(info) << "printed camera: " << int(in / secs) << " decoded/s, " << int(shown / secs) << " shown/s, decode "
                                    << (in > 0 ? int(m_stat_decode_ms / in) : 0) << " ms, picture " << (shown > 0 ? int(m_stat_encode_us / 1000 / shown) : 0)
                                    << " ms, skipped " << int(m_stat_skipped) << ", " << int(m_bytes_in * 8 / 1000 / secs) << " kbit/s in, longest wait "
                                    << m_stat_gap_max.exchange(0) << " ms, " << m_stat_gap_long.exchange(0) << " waits over 150 ms";
            m_bytes_in = 0;
            m_stat_since = Clock::now();
            m_stat_in = 0; m_stat_shown = 0; m_stat_skipped = 0; m_stat_decode_ms = 0; m_stat_encode_us = 0;
        }
    }

    static double now_minus(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

    AVCodecContext*         m_codec{nullptr};
    AVFrame*                m_frame{nullptr};
    AVPacket*               m_packet{nullptr};
    SwsContext*             m_sws{nullptr}; // the JPEG thread's own
    std::mutex              m_enc_mutex;
    std::condition_variable m_enc_wake;
    std::deque<AVFrame*>    m_enc_line; // decoded pictures waiting for the JPEG thread
    bool                    m_enc_started{false};
    Clock::time_point       m_stat_since{Clock::now()};
    int                     m_stat_in{0}, m_stat_skipped{0};
    std::atomic<int>        m_stat_shown{0};
    std::atomic<long long>  m_stat_encode_us{0};
    double                  m_stat_decode_ms{0};
#endif

    // Hands one whole picture to the phone's live view, if one is watching (see set_video).
    void tap(const std::vector<Bytes>& nals, bool key)
    {
        std::function<void(std::string, bool)> to;
        {
            std::lock_guard<std::mutex> lock(m_tap_mutex);
            to = m_tap;
        }
        if (!to)
            return;
        m_last_ask = Clock::now(); // someone is watching: keep the camera running
        auto put32 = [](std::string& s, uint32_t v) {
            s.push_back(static_cast<char>(v >> 24)); s.push_back(static_cast<char>(v >> 16));
            s.push_back(static_cast<char>(v >> 8));  s.push_back(static_cast<char>(v));
        };
        std::string frame;
        frame.reserve(16 + (key ? m_sps.size() + m_pps.size() + 8 : 0));
        frame.push_back('V');
        frame.push_back(key ? 1 : 0);
        put32(frame, m_k2 ? static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count() * 90) : m_stamp);
        auto unit = [&](const Bytes& n) {
            put32(frame, static_cast<uint32_t>(n.size()));
            frame.append(reinterpret_cast<const char*>(n.data()), n.size());
        };
        if (key) {
            unit(m_sps);
            unit(m_pps);
        }
        for (const Bytes& n : nals)
            unit(n);
        to(std::move(frame), key);
    }


    asio::io_context                                          m_io;
    asio::executor_work_guard<asio::io_context::executor_type> m_work;
    asio::steady_timer                                        m_watch, m_again, m_pace;
    std::shared_ptr<asio::ssl::context>                       m_ssl; // shared: a connection saying goodbye keeps its own
    std::shared_ptr<Stream>                                   m_stream;
    std::shared_ptr<tcp::resolver>                            m_resolver;
    std::array<unsigned char, 65536>                          m_chunk{};
    Bytes                                                     m_buf;
    std::vector<std::string>                                  m_out;
    bool                                                      m_writing{false};

    std::string m_host, m_code, m_pin, m_seen_pin, m_realm, m_nonce, m_session, m_track;
    std::function<void(const std::string&)> m_on_pin;
    Step              m_step{Step::Idle};
    int               m_generation{0};
    int               m_cseq{0};
    bool              m_tried_auth{false}, m_stranger{false}, m_saw_keyframe{false};
    bool              m_pictures{false}; // true: JPEG pictures on port 6000; false: RTSP video on port 322
    Clock::time_point m_last_ask{}, m_last_keep_alive{}, m_started_at{}, m_last_encode{};
    Clock::time_point m_streaming_at{}, m_last_picture{};
    int               m_keep_alive_every{25}; // seconds between keep-alives, from the camera's session timeout // for the stalled-camera check in watch()
    uint32_t          m_stamp{0}; // RTP time of the packet being read
    bool              m_k2{false}, m_pacing{false}; // a K2's camera (PrintedK2Video)
    int               m_seq{-1};
    std::shared_ptr<PrintedK2Video> m_k2_video;
    std::deque<std::string> m_waiting; // pictures in line to be shown
    Clock::time_point m_last_in{};
    std::atomic<int>  m_stat_gap_max{0}, m_stat_gap_long{0}; // between pictures shown (publish)
    double            m_every{67}; // ms between pictures, on average
    std::mutex        m_tap_mutex;
    std::function<void(std::string, bool)> m_tap;
    Bytes             m_sps, m_pps, m_fragment;
    std::vector<Bytes> m_unit;
    std::uint64_t      m_bytes_in{0}; // read from the camera since the last note in the log

    mutable std::mutex                 m_mutex;
    std::condition_variable            m_changed;
    std::shared_ptr<const std::string> m_jpeg;
    Clock::time_point                  m_jpeg_at{};
    std::uint64_t                      m_number{0};
    std::string                        m_note{CONNECTING};
};

PrintedCamera::PrintedCamera() : m_impl(std::make_shared<Impl>())
{
    // Never joined: the camera lives as long as the app.
    std::thread([impl = m_impl] { impl->run(); }).detach();
}

PrintedCamera& PrintedCamera::get()
{
    static PrintedCamera* camera = new PrintedCamera();
    return *camera;
}

void PrintedCamera::configure(const std::string& host, const std::string& code, const std::string& pin, std::function<void(const std::string&)> on_pin, bool pictures)
{
    m_impl->configure(host, code, pin, std::move(on_pin), pictures);
}

void PrintedCamera::configure_k2(const std::string& host) { m_impl->configure(host, "", "", nullptr, false, true); }

PrintedCamera::Frame PrintedCamera::frame() { return m_impl->frame(); }
PrintedCamera::Frame PrintedCamera::wait_newer(std::uint64_t number, int ms) { return m_impl->wait_newer(number, ms); }
void PrintedCamera::set_video(std::function<void(std::string, bool)> tap) { m_impl->set_video(std::move(tap)); }

} // namespace Slic3r
