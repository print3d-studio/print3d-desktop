#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// The printer's own camera, read straight from the printer on the local network: live
// H.264 video over RTSP on port 322 (TLS), signed in as "bblp" with the access code, or, on
// the smaller printers, a run of JPEG pictures on port 6000 (TLS, same sign-in). The
// desktop twin of PrinterCamera in the phone app (Camera.swift), step for step.
//
// Each picture is decoded and kept as a JPEG; whoever shows the video asks for the newest
// one. The camera runs only while something keeps asking; a few seconds after the asking
// stops, it closes its connection.
class PrintedCamera
{
public:
    struct Frame
    {
        std::shared_ptr<const std::string> jpeg; // null when there is no recent picture
        std::uint64_t                      number{0};
        std::string                        note;  // why there is no picture, in plain words
    };

    static PrintedCamera& get();

    // Which printer to watch. An empty host stops the camera. `pin` is the camera's
    // certificate remembered from last time (may be empty); `on_pin` is told the
    // certificate seen on a first connection, on the camera's thread.
    // `pictures`: the printer sends a run of JPEG pictures on port 6000 (A1, A1 mini, P1)
    // instead of video on port 322.
    void configure(const std::string& host, const std::string& code, const std::string& pin, std::function<void(const std::string&)> on_pin,
                   bool pictures = false);

    // The newest picture. Asking keeps the camera running.
    Frame frame();
    // Waits up to `ms` for a picture newer than `number`.
    Frame wait_newer(std::uint64_t number, int ms);

private:
    PrintedCamera();
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
