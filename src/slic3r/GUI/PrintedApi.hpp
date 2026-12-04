#pragma once

#include <atomic>
#include "slic3r/Utils/PrintedApiServer.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace Slic3r {
namespace GUI {

// printed's local API: what an AI app can ask of the running app through the connector
// (`printed --printed-mcp`, PrintedMcp.cpp). It answers on this computer only, and only
// requests carrying the key written to <settings>/printed/api.json (readable by this user).
//
//   GET  /v1/status            the project, the plate, the printer
//   GET  /v1/filament          the filament library and what is loaded
//   POST /v1/open  {path}      put a model file on the plate
//   POST /v1/plate {build_plate}  choose the build plate the print is sliced for
//   POST /v1/slice             slice the current plate
//   POST /v1/print             send the sliced plate and start it, through the Send To Printer
//                              window and its checks. The AI asks the user in chat first; their
//                              "print it" is the confirmation, so no button is pressed.
//   GET  /v1/choices           printers, filaments and qualities that can be picked, by name
//   POST /v1/printer-preset {printer}, /v1/filament-preset {filament, number}
//   POST /v1/quality {quality}  pick the quality (process) preset by name
//   POST /v1/supports {on, kind}  supports on or off; kind: tree | normal
//   POST /v1/arrange, /v1/clear  arrange the plate; take everything off it
//   POST /v1/printer/control   {action: pause | resume | stop}
//   GET  /v1/window            a picture of printed's own front window (JPEG, base64)
//   GET  /v1/camera            the newest picture from the printer's camera (JPEG, base64)
//   POST /v1/printer/light     {on}
//   POST /v1/printer/alerts    {action: clear | ignore | clear_all, id}  (hides them in printed)
//
// A print always goes through the Send To Printer window and its checks.
class PrintedApi
{
public:
    static PrintedApi& get();

    // Starts answering. Safe to call more than once. GUI thread.
    void start();

    // Where a page finds the printer's live video (an MJPEG stream on this computer), or an
    // empty string before the API has started.
    std::string camera_url() const;

    // Which AI apps are connected, and the plan: {api, claude_installed, claude_connected,
    // claude_restored, plan: {gate, allowed, price, beta_price}}. Puts printed's entry back in
    // Claude's settings file when the user connected and it has gone. GUI thread.
    nlohmann::json ai_status();
    // printed Pro covers connecting an AI. Until accounts exist it is started on this
    // computer alone (PrintedPolicy.hpp).
    bool plan_allowed() const;
    void start_plan(bool on);
    // Adds or removes printed's connector in Claude Desktop's own settings file. Returns an
    // error to show, or an empty string.
    std::string connect_claude();
    std::string disconnect_claude();

    // For a connection link (an AI app that reaches PRINT3D through the relay; PrintedRelay).
    // The tools such an app may use, as a JSON array with nothing about how each is carried
    // out: every tool but the ones that only make sense on this computer. Any thread.
    static std::string link_tools();
    // Carries out one of them, exactly as the connector on this computer would, and gives the
    // result an AI app expects ({"content": [...], "isError": bool}) as JSON text. Any thread.
    std::string link_call(const std::string& tool, const std::string& args);
    // One ask from the PRINT3D phone app, away from home, through the relay: {"ok", "data",
    // "error"} as JSON text. Any thread. Only what the phone's own screens do is allowed.
    std::string phone_ask(const std::string& what, const std::string& args);

private:
    PrintedApi() = default;
    PrintedApiServer::Answer handle(const std::string& method, const std::string& path, const std::string& body);

    PrintedApiServer m_server;
    int              m_port{0};
    std::string      m_camera_key;
    std::atomic<bool> m_plan_ok{false};
};

} // namespace GUI
} // namespace Slic3r
