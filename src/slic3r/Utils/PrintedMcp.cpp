#include "PrintedMcp.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/system/error_code.hpp>

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <string>

namespace Slic3r {

namespace {

using json      = nlohmann::json;
namespace asio  = boost::asio;
namespace beast = boost::beast;
namespace http  = beast::http;

// Where the running app leaves the local API's port and key (PrintedApi writes it).
std::string api_file()
{
    auto env = [](const char* name) {
        const char* v = std::getenv(name);
        return std::string(v != nullptr ? v : "");
    };
    if (const std::string given = env("PRINTED_API_FILE"); !given.empty())
        return given;
#if defined(_WIN32)
    return env("APPDATA") + "\\printed\\printed\\api.json";
#elif defined(__APPLE__)
    return env("HOME") + "/Library/Application Support/printed/printed/api.json";
#else
    const std::string xdg = env("XDG_CONFIG_HOME");
    return (xdg.empty() ? env("HOME") + "/.config" : xdg) + "/printed/printed/api.json";
#endif
}

struct Reply
{
    bool        reached{false};
    int         status{0};
    json        body;
    std::string text() const
    {
        if (!reached)
            return "printed is not open on this computer. Ask the user to open printed, then try again.";
        if (body.is_object() && body.contains("error") && body["error"].is_string())
            return body["error"].get<std::string>();
        return body.dump(1);
    }
    bool ok() const { return reached && status >= 200 && status < 300; }
};

// One request to the running app. A new connection each time: the app may have been
// closed and opened again (new port, new key) since the last one.
Reply call(const std::string& method, const std::string& path, const json& body = json())
{
    Reply reply;
    try {
        json info;
        {
            std::ifstream in(api_file());
            if (!in.good())
                return reply;
            info = json::parse(in, nullptr, false);
        }
        if (!info.is_object() || !info.contains("port") || !info["port"].is_number_integer() || !info.contains("token") ||
            !info["token"].is_string())
            return reply;

        asio::io_context          io;
        asio::ip::tcp::socket     socket(io);
        boost::system::error_code ec;
        socket.connect({asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(info["port"].get<int>())}, ec);
        if (ec)
            return reply;

        http::request<http::string_body> req(method == "POST" ? http::verb::post : http::verb::get, path, 11);
        req.set(http::field::host, "127.0.0.1");
        req.set(http::field::authorization, "Bearer " + info["token"].get<std::string>());
        req.set(http::field::content_type, "application/json");
        req.set(http::field::connection, "close");
        req.body() = body.is_null() ? std::string() : body.dump();
        req.prepare_payload();
        http::write(socket, req, ec);
        if (ec)
            return reply;

        beast::flat_buffer                buffer;
        http::response<http::string_body> res;
        http::read(socket, buffer, res, ec);
        if (ec)
            return reply;
        reply.reached = true;
        reply.status  = static_cast<int>(res.result_int());
        reply.body    = json::parse(res.body(), nullptr, false);
        if (reply.body.is_discarded())
            reply.body = json{{"error", "printed gave an answer that could not be read."}};
    } catch (const std::exception&) {
        reply.reached = false;
    }
    return reply;
}

json tool(const char* name, const char* description, json properties = json::object(), json required = json::array())
{
    return {{"name", name},
            {"description", description},
            {"inputSchema", {{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}}}};
}

json tools()
{
    return json::array({
        tool("printed_status",
             "What printed and the user's 3D printer are doing right now: the open project, whether the plate is sliced "
             "(print time, grams, and planned_spools: which loaded spool each filament would print from), the settings (printer, "
             "filament, quality, supports), the printer's state, "
             "temperatures, progress of a running print, and the spools loaded. "
             "Call this first, and again to follow a slice or a print."),
        tool("printed_filament", "The user's filament library in printed: every spool, its material, colour, grams left, "
                                 "and which spools are loaded in the printer."),
        tool("printed_open_model",
             "Opens a 3D model file that is on this computer in printed and puts it on the plate. Takes the full path of "
             "an STL, 3MF, STEP or OBJ file. To print something you designed, save it as a file first, then open it.",
             {{"path", {{"type", "string"}, {"description", "Full path of the model file on this computer."}}}}, json::array({"path"})),
        tool("printed_slice", "Slices the current plate with the printer, filament and quality chosen in printed. Slicing "
                              "takes from seconds to minutes: call printed_status until it says the plate is sliced."),
        tool("printed_set_build_plate",
             "Chooses the build plate the print is sliced for. It must match the plate that is really on the printer: "
             "printed cannot see the bed, so ask the user if you are not sure. Slice again afterwards.",
             {{"build_plate", {{"type", "string"}, {"description", "Textured PEI, Smooth PEI, Cool Plate, Textured Cool Plate, Engineering Plate or Cool Plate SuperTack."}}}},
             json::array({"build_plate"})),
        tool("printed_print",
             "Sends the sliced plate to the printer and starts the print. ALWAYS ask the user first: tell them the build "
             "plate, the print time, and which spool each filament will print from (planned_spools in printed_status: slot, "
             "material, colour), ask them to check that plate is on the printer and the bed is clear, and call this only "
             "after they say to print. To use a different spool than planned, pass spools. printed then sends and starts it "
             "with no button to press, unless something is in the way (printer busy or offline, no matching spool, wrong "
             "printer model). Call printed_status a few seconds later and read last_send to tell the user how it went.",
             {{"spools",
               {{"type", "object"},
                {"description", "Optional. The spool for a filament: the filament's number from planned_spools as the key, a slot A1 to A4 as the value, for example {\"0\": \"A3\"}."},
                {"additionalProperties", {{"type", "string"}}}}}}),
        tool("printed_set_quality",
             "Picks the print quality (layer height and speed profile) by name. The names that fit this printer are in "
             "printed_status under settings.qualities. Slice again afterwards.",
             {{"quality", {{"type", "string"}, {"description", "One of the names in settings.qualities."}}}}, json::array({"quality"})),
        tool("printed_set_supports",
             "Turns supports on or off for the plate. Use them for overhangs that would print in mid-air. Slice again afterwards.",
             {{"on", {{"type", "boolean"}}}, {"kind", {{"type", "string"}, {"enum", json::array({"tree", "normal"})}, {"description", "Optional. tree is the usual choice."}}}},
             json::array({"on"})),
        tool("printed_arrange", "Arranges everything on the plate so it fits and nothing overlaps. Slice again afterwards."),
        tool("printed_clear_plate", "Takes every model off the plate. Ask the user first if the models are not ones you put there."),
        tool("printed_pause", "Pauses the print that is running."),
        tool("printed_stop", "Stops the print that is running, for good: it cannot be resumed and the part is lost. ALWAYS ask the user first, "
                             "unless they have just told you to stop it."),
        tool("printed_resume", "Resumes a paused print."),
        tool("printed_camera", "A picture from the printer's own camera, taken now: look at the bed and the print. Use it to check "
                               "the bed is clear before a print, or how a running print looks."),
        tool("printed_alerts",
             "Clears or ignores the printer's alerts in printed (the alerts are listed in printed_status, each with an "
             "id). clear hides one until the printer stops reporting it; ignore hides a minor one for good; clear_all "
             "clears every one. This only tidies printed: it fixes nothing on the printer, so tell the user what the alert "
             "said first.",
             {{"action", {{"type", "string"}, {"enum", json::array({"clear", "ignore", "clear_all"})}}},
              {"id", {{"type", "string"}, {"description", "The alert's id from printed_status. Not needed for clear_all."}}}},
             json::array({"action"})),
        tool("printed_light", "Turns the printer's light on or off.",
             {{"on", {{"type", "boolean"}, {"description", "true for on, false for off."}}}}, json::array({"on"})),
    });
}

json run_tool(const std::string& name, const json& args)
{
    Reply r;
    if (name == "printed_camera") {
        r = call("GET", "/v1/camera");
        if (r.ok() && r.body.is_object() && r.body.contains("jpeg_base64"))
            return {{"content", json::array({{{"type", "image"}, {"data", r.body["jpeg_base64"]}, {"mimeType", "image/jpeg"}}})}, {"isError", false}};
        return {{"content", json::array({{{"type", "text"}, {"text", r.text()}}})}, {"isError", true}};
    }
    if (name == "printed_status")
        r = call("GET", "/v1/status");
    else if (name == "printed_filament")
        r = call("GET", "/v1/filament");
    else if (name == "printed_open_model")
        r = call("POST", "/v1/open", {{"path", args.value("path", std::string())}});
    else if (name == "printed_set_build_plate")
        r = call("POST", "/v1/plate", {{"build_plate", args.value("build_plate", std::string())}});
    else if (name == "printed_slice")
        r = call("POST", "/v1/slice");
    else if (name == "printed_print")
        r = call("POST", "/v1/print", args.contains("spools") && args["spools"].is_object() ? json{{"spools", args["spools"]}} : json::object());
    else if (name == "printed_set_quality")
        r = call("POST", "/v1/quality", {{"quality", args.value("quality", std::string())}});
    else if (name == "printed_set_supports")
        r = call("POST", "/v1/supports", args.contains("kind") ? json{{"on", args.value("on", false)}, {"kind", args.value("kind", std::string())}} : json{{"on", args.value("on", false)}});
    else if (name == "printed_arrange")
        r = call("POST", "/v1/arrange");
    else if (name == "printed_clear_plate")
        r = call("POST", "/v1/clear");
    else if (name == "printed_stop")
        r = call("POST", "/v1/printer/control", {{"action", "stop"}});
    else if (name == "printed_pause")
        r = call("POST", "/v1/printer/control", {{"action", "pause"}});
    else if (name == "printed_resume")
        r = call("POST", "/v1/printer/control", {{"action", "resume"}});
    else if (name == "printed_alerts")
        r = call("POST", "/v1/printer/alerts", {{"action", args.value("action", std::string())}, {"id", args.value("id", std::string())}});
    else if (name == "printed_light")
        r = call("POST", "/v1/printer/light", {{"on", args.value("on", true)}});
    else
        return {{"content", json::array({{{"type", "text"}, {"text", "printed has no tool called " + name + "."}}})}, {"isError", true}};
    return {{"content", json::array({{{"type", "text"}, {"text", r.text()}}})}, {"isError", !r.ok()}};
}

void send(const json& message)
{
    // One message per line; "replace" keeps a stray byte from stopping the whole connector.
    std::cout << message.dump(-1, ' ', false, json::error_handler_t::replace) << "\n" << std::flush;
}

} // namespace

int printed_mcp_main()
{
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty() || line == "\r")
            continue;
        const json msg = json::parse(line, nullptr, false);
        if (!msg.is_object()) {
            send({{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "Parse error"}}}});
            continue;
        }
        const std::string method = msg.value("method", std::string());
        if (!msg.contains("id") || msg["id"].is_null())
            continue; // a notification (or a reply): nothing to answer
        const json id     = msg["id"];
        const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();
        json       result;
        try {
            if (method == "initialize") {
                result = {{"protocolVersion", params.value("protocolVersion", std::string("2024-11-05"))},
                          {"capabilities", {{"tools", json::object()}}},
                          {"serverInfo", {{"name", "printed"}, {"version", "1"}}},
                          {"instructions",
                           "printed is the user's 3D printing app: slicer, printer control and filament library. Starting a "
                           "print: ask the user in chat first, every time. Their go-ahead is the confirmation."}};
            } else if (method == "ping") {
                result = json::object();
            } else if (method == "tools/list") {
                result = {{"tools", tools()}};
            } else if (method == "tools/call") {
                const json args = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : json::object();
                result = run_tool(params.value("name", std::string()), args);
            } else if (method == "resources/list") {
                result = {{"resources", json::array()}};
            } else if (method == "prompts/list") {
                result = {{"prompts", json::array()}};
            } else {
                send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", -32601}, {"message", "Method not found"}}}});
                continue;
            }
        } catch (const std::exception& e) {
            send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", -32603}, {"message", e.what()}}}});
            continue;
        }
        send({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
    }
    return 0;
}

} // namespace Slic3r
