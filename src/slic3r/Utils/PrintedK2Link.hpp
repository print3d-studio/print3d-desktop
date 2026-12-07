#pragma once

#include "PrintedLink.hpp"

#include <memory>
#include <string>

namespace Slic3r {

// printed's connection to a Creality printer on the local network (written for the K2; the K1 and
// Ender-3 V3 families speak the same websocket). No access code: it answers on two plain ports.
//   9999  Creality's own websocket. It pushes the printer's state as it changes, and answers
//         {"method":"get","params":{"boxsInfo":1}} with the CFS spools.
//   7125  Moonraker (Klipper). Polled for print state and temperatures. The K2 family has it from the
//         factory; most K1 and Ender-3 V3 printers do not, and then the websocket does everything.
// Everything heard is kept and passed on whole, as {"k2": {"moon", "ws", "boxs"}}, about once
// a second; the pages turn it into a printer report (hubcore.js, k2Report).
// Commands come from the pages as {"k2": {"gcode": "..."}} (hubcore.js, k2Command decides which)
// and run through Moonraker; nothing else is ever sent.
//
// Same callbacks as PrintedLink, called on the link's own thread. on_serial carries the
// printer's serial number when the websocket gives one.
class PrintedK2Link
{
public:
    using State     = PrintedLink::State;
    using Callbacks = PrintedLink::Callbacks;

    explicit PrintedK2Link(Callbacks callbacks);
    ~PrintedK2Link();
    PrintedK2Link(const PrintedK2Link&) = delete;
    PrintedK2Link& operator=(const PrintedK2Link&) = delete;

    // Opens the connection and keeps it open, reconnecting when it drops.
    // usr_data: this model keeps its files under /usr/data (K1, Ender-3 V3), not /mnt/UDISK.
    // self_test: the start command may carry enableSelfTest (the models that can take a CFS).
    void start(const std::string& host, bool usr_data = false, bool self_test = true);
    void stop();
    // Runs one page command ({"k2": {"gcode": "..."}}). Ignored unless connected.
    void send(const std::string& json);

private:
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
