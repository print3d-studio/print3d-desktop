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

#include <atomic>
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <chrono>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>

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
            return "PRINT3D is not open on this computer. Ask the user to open PRINT3D, then try again.";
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
            reply.body = json{{"error", "PRINT3D gave an answer that could not be read."}};
    } catch (const std::exception&) {
        reply.reached = false;
    }
    return reply;
}

// What the connector can do is written down by the app itself, in tools.json beside its key
// (PrintedApi.cpp): each tool's name, description and inputs for the AI, and the request it
// stands for. So a newer printed brings new tools without this helper being restarted.
std::string tools_file()
{
    std::string file = api_file();
    const size_t at  = file.rfind("api.json");
    return at == std::string::npos ? file + ".tools" : file.substr(0, at) + "tools.json";
}

std::string read_tools_text()
{
    std::ifstream in(tools_file());
    if (!in.good())
        return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

json load_tools()
{
    const json j = json::parse(read_tools_text(), nullptr, false);
    if (j.is_object() && j.contains("tools") && j["tools"].is_array() && !j["tools"].empty())
        return j["tools"];
    // printed has never been opened on this computer: one tool, which says so when called.
    return json::array({{{"name", "printed_status"},
                         {"description", "What PRINT3D and the user's 3D printer are doing right now. PRINT3D must be open on this computer."},
                         {"inputSchema", {{"type", "object"}, {"properties", json::object()}, {"required", json::array()}}},
                         {"annotations", {{"readOnlyHint", true}, {"openWorldHint", false}}},
                         {"method", "GET"},
                         {"path", "/v1/status"}}});
}

// The list as an AI app wants it: no word of how a tool is carried out.
json tools()
{
    json out = json::array();
    for (const json& t : load_tools())
        if (t.is_object() && t.contains("name")) {
            json one = {{"name", t["name"]},
                        {"description", t.value("description", std::string())},
                        {"inputSchema", t.contains("inputSchema") ? t["inputSchema"] : json{{"type", "object"}, {"properties", json::object()}}}};
            if (t.contains("annotations") && t["annotations"].is_object())
                one["annotations"] = t["annotations"];
            out.push_back(std::move(one));
        }
    return out;
}

json text_result(const std::string& text, bool error)
{
    return {{"content", json::array({{{"type", "text"}, {"text", text}}})}, {"isError", error}};
}

json run_tool(const std::string& name, const json& args)
{
    for (const json& t : load_tools()) {
        if (!t.is_object() || t.value("name", std::string()) != name)
            continue;
        const std::string method = t.value("method", std::string("GET"));
        const std::string path   = t.value("path", std::string());
        if (path.rfind("/v1/", 0) != 0)
            break;
        // What the AI passed, with anything the tool always sends laid over it.
        json body = args.is_object() ? args : json::object();
        if (t.contains("body") && t["body"].is_object())
            for (const auto& [key, value] : t["body"].items())
                body[key] = value;
        const Reply r = call(method, path, method == "POST" ? body : json());
        const std::string image = t.value("image", std::string());
        if (!image.empty() && r.ok() && r.body.is_object() && r.body.contains(image) && r.body[image].is_string())
        {
            json out = {{"content", json::array({{{"type", "image"}, {"data", r.body[image]}, {"mimeType", "image/jpeg"}}})}, {"isError", false}};
            if (t.contains("image_note") && t["image_note"].is_string())
                out["content"].push_back({{"type", "text"}, {"text", t["image_note"]}});
            return out;
        }
        return text_result(r.text(), !r.ok());
    }
    return text_result("PRINT3D has no tool called " + name + ".", true);
}

std::mutex g_out;

void send(const json& message)
{
    // One message per line; "replace" keeps a stray byte from stopping the whole connector.
    std::lock_guard<std::mutex> lock(g_out);
    std::cout << message.dump(-1, ' ', false, json::error_handler_t::replace) << "\n" << std::flush;
}

} // namespace

int printed_mcp_main()
{
#ifdef _WIN32
    // The AI app reads one JSON message per line: no "\r" added to each line on Windows.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    // A newer printed writes a new list of tools: tell the AI app to read it again.
    std::atomic<bool> ready{false};
    std::thread([&ready] {
        std::string seen = read_tools_text();
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            const std::string now = read_tools_text();
            if (now == seen || now.empty())
                continue;
            seen = now;
            if (ready.load())
                send({{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}});
        }
    }).detach();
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
        if (method == "notifications/initialized")
            ready.store(true);
        if (!msg.contains("id") || msg["id"].is_null())
            continue; // a notification (or a reply): nothing to answer
        const json id     = msg["id"];
        const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();
        json       result;
        try {
            if (method == "initialize") {
                result = {{"protocolVersion", params.value("protocolVersion", std::string("2024-11-05"))},
                          {"capabilities", {{"tools", {{"listChanged", true}}}}},
                          {"serverInfo", {{"name", "printed"}, {"version", "1"}}},
                          {"instructions",
                           "PRINT3D is the user's 3D printing app: slicer, printer control and filament library. Starting a "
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
