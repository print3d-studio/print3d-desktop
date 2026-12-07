#pragma once

#include <memory>
#include <string>

namespace Slic3r {

// A Creality K2's camera on the Printer page. The K2 offers its video (WebRTC) over UDP and over TCP. Over UDP a Mac
// loses 6 to 8% of it and the picture breaks up; over TCP nothing is lost (measured 2026-12-07). The page's own WebRTC
// cannot use TCP, so this stands between them: the page talks UDP to it, inside this computer, and it talks TCP to the
// printer. Each message is passed on as it is (the video stays encrypted between the printer and the page); over TCP a
// message has its length, two bytes, in front (RFC 4571).
class PrintedCamBridge
{
public:
    // Connects to the printer's TCP port and waits for the page on `me`, this computer's own address. Returns the UDP
    // port the page should use, or 0. One at a time: starting one ends the last. It ends by itself when the printer
    // hangs up or the page has been silent for half a minute.
    static unsigned short open(const std::string& host, unsigned short port, const std::string& me);
    static void           close();
    // How the last one went, for finding out why there is no picture: connected or not, and how many messages each way.
    static std::string    said();
};

} // namespace Slic3r
