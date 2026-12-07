#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r {

// A Creality K2's camera. It only speaks WebRTC: one HTTP question on port 8000, then STUN, DTLS and SRTP. It offers the
// video over UDP and over TCP. Over UDP a Mac loses 6 to 8% of it during a print and the picture breaks up; over TCP
// nothing is missing (measured 2026-12-07, the two one after the other). A web page cannot use the TCP one, so the app
// receives the video itself. It only receives: H.264 in RTP packets, handed on one by one (PrintedCamera reads them).
class PrintedK2Video
{
public:
    struct Hooks
    {
        std::function<void(std::vector<unsigned char>)> packet; // one RTP packet, decrypted
        std::function<void(const std::string&)>         ended;  // it stopped by itself, and why in plain words; nothing is called after it
    };

    // Both hooks are called on the receiver's own thread, and not after stop() has been called.
    static std::shared_ptr<PrintedK2Video> start(const std::string& host, Hooks hooks);
    void                                   stop();

    class Impl;
    explicit PrintedK2Video(std::shared_ptr<Impl> impl) : m_impl(std::move(impl)) {}
    ~PrintedK2Video() { stop(); }

private:
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
