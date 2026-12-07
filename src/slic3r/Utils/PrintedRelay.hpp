#pragma once

#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// PRINT3D's line to its relay. The app dials out (a WebSocket over TLS to <relay>/v1/home,
// carrying this computer's device key) and holds the connection open; nothing on this
// computer or network is opened to the internet. What an AI app asks over a connection link
// comes down this line as {"t":"call","id","tool","args","link","link_id"} and goes back as
// {"t":"reply","id","result"}. The PRINT3D phone app, away from home, reaches this computer
// the same way: its asks come down as {"t":"ask","id","what","args","device"} and go back as
// {"t":"answer","id","ok","data","error"}. When the line drops it is dialled again, slowly at first and
// then once a minute.
//
// Everything runs on the line's own thread; each request is carried out on a thread of its
// own, so a slow one (a slice) does not hold up a quick one (the camera). The callbacks are
// called on those threads: the owner hops to its own.
class PrintedRelay
{
public:
    enum class State {
        Off,       // not asked to connect
        Dialling,  // trying, or waiting to try again
        Up,        // connected
        Refused,   // the relay did not accept the key: sign in again
        Replaced   // another computer on this account took the line; this one stops dialling
    };

    struct Callbacks
    {
        // The tools an AI may use over a link, as a JSON array (text).
        std::function<std::string()> tools;
        // Carries out one request. Takes the tool's name, its arguments (JSON text) and the
        // link it came on; returns the result as JSON text ({"content": [...], "isError": bool}).
        std::function<std::string(const std::string& tool, const std::string& args, const std::string& link_id, const std::string& link_name)> call;
        std::function<void(State)> on_state;
        // Carries out one ask from a phone: what it is ("api", "camera" ...), its arguments
        // (JSON text) and which phone. Returns {"ok": bool, "data": ..., "error": "..."} as JSON text.
        std::function<std::string(const std::string& what, const std::string& args, const std::string& device)> ask;
        // The relay says whether any phone is watching live video ({"t":"video","on"}). On the line's thread.
        std::function<void(bool on)> video;
    };

    PrintedRelay();
    ~PrintedRelay();
    PrintedRelay(const PrintedRelay&) = delete;
    PrintedRelay& operator=(const PrintedRelay&) = delete;

    // `url` is the relay's address ("https://..."; "http://" only for a relay on this computer
    // during development). Replaces any connection already held.
    void start(const std::string& url, const std::string& key, Callbacks callbacks);
    void stop();
    // One live-video frame for the watching phones, sent as a binary message. Safe from any
    // thread; dropped when the line is down, and dropped until the next key frame when the line
    // cannot keep up.
    void send_video(std::string frame, bool key);
    // One message for the relay itself (what a phone should be told), as JSON text. Safe from any
    // thread; false when the line is down.
    bool send(std::string text);

private:
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
