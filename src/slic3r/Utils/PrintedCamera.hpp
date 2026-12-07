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
    // A Creality whose camera speaks WebRTC (the K2 family, newer K1s): PrintedK2Video receives it. No code is needed.
    void configure_k2(const std::string& host);

    // The newest picture. Asking keeps the camera running.
    Frame frame();
    // Waits up to `ms` for a picture newer than `number`.
    Frame wait_newer(std::uint64_t number, int ms);

    // Live video for the PRINT3D phone away from home: while a tap is set, each whole picture
    // of the printer's H.264 video goes to it as it arrives, packed as
    //   'V', flags (1 = key frame), the RTP time (4 bytes), then for each unit its length
    //   (4 bytes) and the unit; a key frame starts with the SPS and PPS units.
    // The tap is called on the camera's thread and keeps the camera running. Pass nullptr to
    // stop. Printers that send pictures instead of video (port 6000) never call it.
    void set_video(std::function<void(std::string frame, bool key)> tap);

private:
    PrintedCamera();
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
