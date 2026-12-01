#pragma once

#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// printed's own connection to a printer on the local network: MQTT 3.1.1 over TLS on port
// 8883, the channel a Bambu Lab printer opens in LAN Only Mode with Developer Mode on. It
// is the desktop twin of PrinterLink in the phone app (Direct.swift) and follows it step
// for step: user "bblp" with the access code, subscribe to device/<serial>/report, ask
// for a full report, then pass every report on untouched.
//
// The printer signs its own certificate, so there is no authority to check it against.
// Instead the certificate seen on the first connection is remembered (its SHA-256, the
// "pin") and a different one later is refused.
//
// Everything runs on the link's own thread. The callbacks are called on that thread; the
// owner is expected to hop to its own.
class PrintedLink
{
public:
    enum class State { Idle, Connecting, Connected, Failed };

    struct Callbacks
    {
        std::function<void(State, const std::string& error)> on_state;
        std::function<void(const std::string& json)>          on_report;
        std::function<void(const std::string& serial)>        on_serial;
        std::function<void(const std::string& pin)>           on_pin;   // first certificate seen for this host
    };

    explicit PrintedLink(Callbacks callbacks);
    ~PrintedLink();
    PrintedLink(const PrintedLink&) = delete;
    PrintedLink& operator=(const PrintedLink&) = delete;

    // Opens the connection and keeps it open, reconnecting when it drops. `serial` and `pin`
    // may be empty on the first connection to a printer.
    void start(const std::string& host, const std::string& code, const std::string& serial, const std::string& pin);
    void stop();
    // Sends one JSON command to the printer. Ignored unless connected.
    void send(const std::string& json);

private:
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
