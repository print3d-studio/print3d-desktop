#pragma once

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
//   POST /v1/slice             slice the current plate
//   POST /v1/print             open the Send To Printer window; the user presses Send And Print
//   POST /v1/printer/control   {action: pause | resume}
//   POST /v1/printer/light     {on}
//
// Starting a print is never done from here: /v1/print only opens the window.
class PrintedApi
{
public:
    static PrintedApi& get();

    // Starts answering. Safe to call more than once. GUI thread.
    void start();

    // Which AI apps are connected: {api, claude_installed, claude_connected}.
    nlohmann::json ai_status() const;
    // Adds or removes printed's connector in Claude Desktop's own settings file. Returns an
    // error to show, or an empty string.
    std::string connect_claude();
    std::string disconnect_claude();

private:
    PrintedApi() = default;
    PrintedApiServer::Answer handle(const std::string& method, const std::string& path, const std::string& body);

    PrintedApiServer m_server;
    int              m_port{0};
};

} // namespace GUI
} // namespace Slic3r
