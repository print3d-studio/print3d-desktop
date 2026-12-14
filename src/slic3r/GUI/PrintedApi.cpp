#include "PrintedApi.hpp"

#include "GLToolbar.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "Notebook.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "PrintedAccount.hpp"
#include "PrintedHub.hpp"
#include "PrintedPolicy.hpp"
#include "PrintedEasy.hpp"
#include "PrintedSend.hpp"
#include "Tab.hpp"

#include "libslic3r/Format/bbs_3mf.hpp"
#include "slic3r/Utils/PrintedCamera.hpp"
#include "slic3r/Utils/PrintedWindowShot.hpp"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

#include <set>
#include <thread>
#include <cctype>
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/erase.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <wx/app.h>
#include <wx/base64.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <wx/event.h>
#include <wx/stdpaths.h>
#include <wx/string.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <future>
#include <memory>
#include <utility>
#include <vector>

namespace Slic3r {
namespace GUI {

using json   = nlohmann::json;
using Answer = PrintedApiServer::Answer;
namespace fs = boost::filesystem;

namespace {

const char* const BUSY = "PRINT3D is busy with something on screen. Try again in a moment.";

Answer answer(int status, const json& body) { return {status, body.dump(-1, ' ', false, json::error_handler_t::replace)}; }
Answer fail(int status, const std::string& why) { return answer(status, {{"error", why}}); }

// Runs `fn` on the GUI thread and waits for what it returns. The API's own threads must not
// touch the app directly.
template<class F> bool on_gui_wait(F fn, Answer& out, int seconds)
{
    auto done   = std::make_shared<std::promise<Answer>>();
    auto future = done->get_future();
    if (wxTheApp == nullptr)
        return false;
    wxTheApp->CallAfter([done, fn]() mutable {
        try {
            done->set_value(fn());
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "printed API: " << e.what();
            done->set_value(fail(500, "PRINT3D could not do that."));
        }
    });
    if (future.wait_for(std::chrono::seconds(seconds)) != std::future_status::ready)
        return false;
    out = future.get();
    return true;
}

// Asks one of printed's pages, which hold the printer's state and the filament library
// (hubcore.js), the same request the pages make themselves.
Answer ask_page(const std::string& method, const std::string& path, const std::string& body)
{
    auto done   = std::make_shared<std::promise<Answer>>();
    auto future = done->get_future();
    if (wxTheApp == nullptr)
        return fail(503, BUSY);
    wxTheApp->CallAfter([done, method, path, body] {
        PrintedHub::get().ask_page(method, path, body, [done](int status, const std::string& text) {
            try {
                done->set_value(Answer{status, text});
            } catch (const std::exception&) {
                // answered twice, or after the wait ended
            }
        });
    });
    if (future.wait_for(std::chrono::seconds(6)) != std::future_status::ready)
        return fail(503, BUSY);
    return future.get();
}

// A Creality's slots are 1A to 1D on its screen and in the app; PRINT3D keeps them as A1 to A4. Either name is taken from an
// AI, and it is always told the one the user sees.
std::string kept_slot(std::string name)
{
    boost::algorithm::erase_all(name, " ");
    const std::string up = boost::algorithm::to_upper_copy(name);
    return up.size() == 2 && up[0] == '1' && up[1] >= 'A' && up[1] <= 'D' ? std::string("A") + static_cast<char>('1' + (up[1] - 'A')) : name;
}

std::string shown_slot(const std::string& slot)
{
    return printed_is_creality(PrintedHub::get().printer_model()) && slot.size() == 2 && slot[0] == 'A' && slot[1] >= '1' && slot[1] <= '4' ?
               std::string("1") + static_cast<char>('A' + (slot[1] - '1')) : slot;
}

// The printer's state, cut down to what someone asking "what is it doing" needs.
json short_printer(const json& st)
{
    if (!st.is_object())
        return {{"error", "The printer's state is not known yet."}};
    json out = json::object();
    for (const char* key : {"printer_name", "connected", "state", "job", "percent", "remaining_min", "layer", "total_layers", "bed", "chamber",
                            "door", "light", "speed", "ext", "plate_report"})
        if (st.contains(key))
            out[key] = st[key];
    out["nozzles"] = json::array();
    if (st.contains("nozzles") && st["nozzles"].is_array())
        for (const json& n : st["nozzles"])
        {
            json nozzle = {{"role", n.value("role", std::string())}, {"temp", n.value("temp", 0)}, {"target", n.value("target", 0)}};
            if (n.contains("size") && n["size"].is_number())
                nozzle["size_mm"] = n["size"]; // the nozzle size the printer says is fitted
            out["nozzles"].push_back(std::move(nozzle));
        }
    out["spools"] = json::array();
    if (st.contains("ams") && st["ams"].is_array())
        for (const json& a : st["ams"])
            out["spools"].push_back({{"slot", shown_slot(a.value("slot", std::string()))},
                                     {"type", a.value("type", std::string())},
                                     {"color", a.contains("color") ? a["color"] : json()},
                                     {"percent_left", a.contains("remain") ? a["remain"] : json()},
                                     {"in_use", a.value("active", false)}});
    // The external spool positions: EXT on a printer with one nozzle, EXT L and EXT R with two.
    out["external_spools"] = json::array();
    if (st.contains("exts") && st["exts"].is_array()) {
        const bool two = st["exts"].size() > 1;
        for (const json& e : st["exts"])
            out["external_spools"].push_back({{"slot", two ? (e.value("unit", 255) == 255 ? "EXT R" : "EXT L") : "EXT"},
                                              {"type", e.value("type", std::string())},
                                              {"color", e.contains("color") ? e["color"] : json()}});
    }
    out["alerts"] = json::array();
    if (st.contains("alerts") && st["alerts"].is_array())
        for (const json& a : st["alerts"])
            out["alerts"].push_back({{"id", a.value("id", std::string())}, {"level", a.value("level", std::string())},
                                     {"title", a.value("title", std::string())}, {"detail", a.value("detail", std::string())},
                                     {"clears", a.value("clears", std::string())}});
    return out;
}

fs::path api_file() { return fs::path(data_dir()) / "printed" / "api.json"; }

// Claude Desktop keeps the tools it may start in this file.
fs::path claude_config()
{
#if defined(_WIN32)
    // Claude Desktop on Windows has kept its settings in three places over its versions; use the
    // newest that exists: %LOCALAPPDATA%\Claude-Data\claude_<id>, then the Microsoft Store package's
    // own folder, then %APPDATA%\Claude.
    if (const char* local = std::getenv("LOCALAPPDATA")) {
        boost::system::error_code ec;
        auto first_dir = [&ec](const fs::path& parent, const std::string& prefix, const fs::path& sub) {
            for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
                std::string name = it->path().filename().string();
                boost::algorithm::to_lower(name);
                const fs::path dir = it->path() / sub;
                if (name.rfind(prefix, 0) == 0 && fs::is_directory(dir, ec))
                    return dir;
            }
            return fs::path();
        };
        fs::path dir = first_dir(fs::path(local) / "Claude-Data", "claude_", fs::path());
        if (dir.empty())
            dir = first_dir(fs::path(local) / "Packages", "claude_", fs::path("LocalCache") / "Roaming" / "Claude");
        if (!dir.empty())
            return dir / "claude_desktop_config.json";
    }
    const char* base = std::getenv("APPDATA");
    return fs::path(base != nullptr ? base : "") / "Claude" / "claude_desktop_config.json";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "") / "Library" / "Application Support" / "Claude" / "claude_desktop_config.json";
#else
    const char* home = std::getenv("HOME");
    return fs::path(home != nullptr ? home : "") / ".config" / "Claude" / "claude_desktop_config.json";
#endif
}

json read_json(const fs::path& file)
{
    boost::nowide::ifstream in(file.string());
    if (!in.good())
        return json::object();
    json j = json::parse(in, nullptr, false);
    return j.is_object() ? j : json();
}

// Claude's settings file as it stands. Claude rewrites this file while it runs, so a read can
// land in the middle of a write: an unreadable file is read again a few times before it counts
// as unreadable, and "unreadable" is never taken to mean "printed is not in it".
enum class ConfigRead { Ok, Missing, Unreadable };
ConfigRead read_claude_config(const fs::path& file, json& config)
{
    boost::system::error_code ec;
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (!fs::exists(file, ec)) {
            config = json::object();
            return ConfigRead::Missing;
        }
        boost::nowide::ifstream in(file.string());
        if (in.good()) {
            config = json::parse(in, nullptr, false);
            if (config.is_object())
                return ConfigRead::Ok;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(70));
    }
    config = json();
    return ConfigRead::Unreadable;
}

// Saved under another name first and then moved into place, so no reader ever sees half a file.
bool write_claude_config(const fs::path& file, const json& config)
{
    const fs::path tmp = fs::path(file.string() + ".printed-tmp");
    {
        boost::nowide::ofstream out(tmp.string(), std::ios::trunc);
        out << config.dump(2, ' ', false, json::error_handler_t::replace) << "\n";
        if (!out.good())
            return false;
    }
    boost::system::error_code ec;
    fs::rename(tmp, file, ec);
    if (ec)
        fs::remove(tmp, ec);
    return !ec;
}

json connector_entry()
{
    return {{"command", wxStandardPaths::Get().GetExecutablePath().utf8_string()}, {"args", json::array({"--printed-mcp"})}};
}

// The name Claude shows for the connector ("Using PRINT3D"). Before Dec 2026 it was "printed", which
// Claude showed as "Printed"; an entry under the old name is moved to the new one.
constexpr const char* CONNECTOR_KEY     = "PRINT3D";
constexpr const char* OLD_CONNECTOR_KEY = "printed";

bool has_connector(const json& config)
{
    return config.is_object() && config.contains("mcpServers") && config["mcpServers"].is_object() &&
           (config["mcpServers"].contains(CONNECTOR_KEY) || config["mcpServers"].contains(OLD_CONNECTOR_KEY));
}

// Puts printed's entry under its name and drops one under the old name.
void put_connector(json& config)
{
    if (!config.contains("mcpServers") || !config["mcpServers"].is_object())
        config["mcpServers"] = json::object();
    config["mcpServers"].erase(OLD_CONNECTOR_KEY);
    config["mcpServers"][CONNECTOR_KEY] = connector_entry();
}

bool connector_current(const json& config)
{
    return has_connector(config) && !config["mcpServers"].contains(OLD_CONNECTOR_KEY) && config["mcpServers"][CONNECTOR_KEY] == connector_entry();
}

// What the user asked for, kept by printed itself: Claude connected, and the plan that allows it.
bool flag(const char* key) { return wxGetApp().app_config->get(key) == "1"; }
void set_flag(const char* key, bool on) { wxGetApp().app_config->set(key, on ? "1" : "0"); }
constexpr const char* WANT_CLAUDE = "printed_ai_claude";
constexpr const char* PLAN_ON     = "printed_pro";

Plater* plater() { return wxGetApp().mainframe != nullptr ? wxGetApp().plater() : nullptr; }

// The slicer's choices as they stand: printer, filaments, quality (and the other qualities that
// fit this printer), supports. GUI thread.
json settings_json()
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    json          out    = json::object();
    out["printer"]   = bundle.printers.get_selected_preset_name();
    out["filaments"] = bundle.filament_presets;
    out["quality"]   = bundle.prints.get_selected_preset_name();
    out["qualities"] = json::array();
    for (size_t i = 0; i < bundle.prints.size(); ++i) {
        const Preset& preset = bundle.prints.preset(i);
        if (preset.is_visible && preset.is_compatible && !preset.is_default)
            out["qualities"].push_back(preset.name);
    }
    const DynamicPrintConfig& cfg = bundle.prints.get_edited_preset().config;
    const auto* on   = cfg.option<ConfigOptionBool>("enable_support");
    const auto* type = cfg.option<ConfigOptionEnum<SupportType>>("support_type");
    out["supports"]     = on != nullptr && on->value;
    out["support_kind"] = type != nullptr && is_tree(type->value) ? "tree" : "normal";
    return out;
}

// Everything an AI app can ask of printed through the connector: what each tool is called,
// what the AI is told about it, what it takes, and the request it stands for. Written to
// tools.json beside the key each time the app starts; the connector reads it from there.
json tool_list()
{
    json list = json::array();
    auto add = [&list](const char* name, const char* method, const char* path, const std::string& description, json properties = json::object(),
                       json required = json::array(), json body = json(), const char* image = "") {
        json t = {{"name", name},
                  {"method", method},
                  {"path", path},
                  {"description", description},
                  {"inputSchema", {{"type", "object"}, {"properties", std::move(properties)}, {"required", std::move(required)}}}};
        if (body.is_object())
            t["body"] = std::move(body);
        if (image[0] != 0)
            t["image"] = image;
        // MCP tool hints. ChatGPT treats a tool without readOnlyHint as a write action (and on some
        // plans hides it), so every GET says it only reads. Nothing here touches anything outside PRINT3D
        // and the user's own printer.
        const bool reads = std::string(method) == "GET";
        t["annotations"] = {{"readOnlyHint", reads}, {"openWorldHint", false}};
        if (!reads)
            t["annotations"]["destructiveHint"] = std::string(name) == "printed_stop" || std::string(name) == "printed_clear_plate";
        list.push_back(std::move(t));
    };
    const json text = {{"type", "string"}};
    auto described = [](const char* type, const char* what) { return json{{"type", type}, {"description", what}}; };

    add("printed_status", "GET", "/v1/status",
        "What PRINT3D and the user's 3D printer are doing right now: the open project, whether the plate is sliced (print time, grams, "
        "and planned_spools: which loaded spool each filament would print from), the settings (printer, filament, quality, supports), "
        "the printer's state, temperatures, progress of a running print, the spools loaded and any alerts. Call this first, and again "
        "to follow a slice or a print.");
    add("printed_camera", "GET", "/v1/camera",
        "A picture from the printer's own camera, taken now: look at the bed and the print. Use it to check the bed is clear before a "
        "print, or how a running print looks. The picture is for you only: the user's AI app does not show it to them. Say what you "
        "see, and if they want to see the printer themselves, tell them to open PRINT3D and press Live View on the Printer page.",
        json::object(), json::array(), json(), "jpeg_base64");
    // Said beside every picture, because AI apps show a tool's picture to the AI and not to the user.
    list.back()["image_note"] = "This picture reached you, not the user: their AI app does not display it. Describe what you see. "
                                "If they want to see the printer for themselves, tell them: \"For a live view, open PRINT3D and press "
                                "Live View on the Printer page.\" Do not say you are showing them the picture.";
    add("printed_look", "GET", "/v1/window",
        "A picture of PRINT3D's own window as the user sees it now: the plate with the models on it, the sliced preview, or whatever "
        "page is open. Use it to check how a model sits on the plate before slicing, or to see what PRINT3D is showing the user.",
        json::object(), json::array(), json(), "jpeg_base64");
    add("printed_filament", "GET", "/v1/filament",
        "The user's filament library in PRINT3D: every spool, its material, colour, grams left, and which spools are loaded in the printer.");
    add("printed_find_printers", "GET", "/v1/find",
        "Looks for 3D printers on the user's home network (takes about six seconds) and lists the ones heard: name, model code, "
        "address, and whether LAN Only Mode is on. It only listens; it connects to nothing. Connecting a printer is done by the "
        "user in PRINT3D, who types the printer's access code themselves.");
    add("printed_switch_printer", "POST", "/v1/printer/switch",
        "Changes which of the user's saved printers PRINT3D is connected to (the live one). printed_status lists them under "
        "printers. Everything after this, status, camera, slicing and printing, is about that printer; PRINT3D also sets the slicer "
        "for its model. Use this to print on a second printer after starting a print on the first. If PRINT3D says a Sport-speed "
        "request would be lost, wait and call printed_status until the first printer shows a layer above 0, then try again; pass "
        "force only if the user says the speed does not matter.",
        {{"printer", described("string", "The printer's name as printed_status lists it.")},
         {"force", described("boolean", "true to change even if a pending Sport-speed request would be lost.")}},
        json::array({"printer"}));
    add("printed_choices", "GET", "/v1/choices",
        "The printers, filament types and print qualities that can be chosen in PRINT3D right now, by name. Read this before "
        "printed_set_printer, printed_set_filament or printed_set_quality.");
    add("printed_open_model", "POST", "/v1/open",
        "Opens a 3D model file that is on this computer in PRINT3D and puts it on the plate. Takes the full path of an STL, 3MF, STEP, "
        "OBJ, GLB, glTF or FBX file (GLB is what most AI model makers export: open it as it is, no need to convert it). A GLB "
        "with colours makes PRINT3D ask the user how to map them; have them answer in PRINT3D. For a model you designed yourself, use printed_make_model instead: it needs no file.",
        {{"path", described("string", "Full path of the model file on this computer.")}}, json::array({"path"}));
    add("printed_make_model", "POST", "/v1/model",
        "Puts a 3D model you designed onto the plate, with no file needed: give the model itself as text, in OBJ format (lines of "
        "'v x y z' for corners and 'f a b c' for triangles) or ASCII STL. Units are millimetres, Z is up, and the model should sit "
        "on Z = 0. Make it one closed solid: every edge shared by exactly two triangles, corners listed anticlockwise seen from "
        "outside. Keep shapes simple and printable (flat base, walls at least 1.2 mm thick). Afterwards call printed_look to check "
        "how it sits on the plate, then choose the spool (printed_choose_spool), then slice.",
        {{"name", described("string", "A short name for the part, such as picture-hook.")},
         {"format", {{"type", "string"}, {"enum", json::array({"obj", "stl"})}, {"description", "obj (preferred) or stl (ASCII)."}}},
         {"content", described("string", "The whole model as text in that format.")}},
        json::array({"name", "format", "content"}));
    add("printed_clear_plate", "POST", "/v1/clear",
        "Takes every model off the plate. Ask the user first if the models are not ones you put there.");
    add("printed_arrange", "POST", "/v1/arrange", "Arranges everything on the plate so it fits and nothing overlaps. Slice again afterwards.");
    add("printed_set_printer", "POST", "/v1/printer-preset",
        "Chooses which printer the plate is prepared for, by name from printed_choices. It must be the printer the print will be sent "
        "to. PRINT3D switches the filament and quality to ones that fit it. Slice again afterwards.",
        {{"printer", described("string", "One of the printer names in printed_choices.")}}, json::array({"printer"}));
    add("printed_set_filament", "POST", "/v1/filament-preset",
        "Chooses the filament type the plate is sliced for (material and brand profile, which sets temperatures and speeds), by name "
        "from printed_choices. It should match the spool the print will use. Slice again afterwards.",
        {{"filament", described("string", "One of the filament names in printed_choices.")},
         {"number", described("integer", "Optional. Which of the project's filaments to change, counting from 0. Leave out for the first.")}},
        json::array({"filament"}));
    add("printed_set_build_plate", "POST", "/v1/plate",
        "Chooses the build plate the print is sliced for. It must match the plate that is really on the printer: PRINT3D cannot see "
        "the plate's kind for itself, so ask the user if you are not sure. Slice again afterwards.",
        {{"build_plate", described("string", "Textured PEI, Smooth PEI, Cool Plate, Textured Cool Plate, Engineering Plate or Cool Plate SuperTack.")}},
        json::array({"build_plate"}));
    add("printed_set_quality", "POST", "/v1/quality",
        "Picks the print quality (layer height and speed profile) by name. The names that fit this printer are in printed_status under "
        "settings.qualities. Slice again afterwards.",
        {{"quality", described("string", "One of the names in settings.qualities.")}}, json::array({"quality"}));
    add("printed_set_supports", "POST", "/v1/supports",
        "Turns supports on or off for the plate. Use them for overhangs that would print in mid-air. Slice again afterwards.",
        {{"on", {{"type", "boolean"}}}, {"kind", {{"type", "string"}, {"enum", json::array({"tree", "normal"})}, {"description", "Optional. tree is the usual choice."}}}},
        json::array({"on"}));
    add("printed_choose_spool", "POST", "/v1/spool",
        "Chooses the loaded spool a one-colour print will use, before slicing: the plate is then sliced for that spool's material, "
        "shown in its colour, and printed from it. Call it before printed_slice for every print. If the user named a colour, find it "
        "in printed_status (spools, A1 to A4 or on a Creality 1A to 1D, and external_spools). If no loaded spool matches, or they named none, list the loaded "
        "colours with their slots and ask which to use. Never slice in one colour and print from another.",
        {{"slot", described("string", "A1 to A4 (1A to 1D on a Creality), or EXT (one nozzle), or EXT L / EXT R (two nozzles), as printed_status lists it.")}},
        json::array({"slot"}));
    add("printed_slice", "POST", "/v1/slice",
        "Slices the current plate with the printer, filament and quality chosen in PRINT3D. Choose the spool with printed_choose_spool "
        "first. Slicing takes from seconds to minutes: call printed_status until it says the plate is sliced.");
    add("printed_print", "POST", "/v1/print",
        "Sends the sliced plate to the printer and starts the print. Before calling it, tell the user the build plate, the print "
        "time, and which spool each filament will print from (planned_spools in printed_status: slot, material, colour), say whether "
        "the bed looks clear in printed_camera, and wait for them to say to print. To use a different spool than planned, "
        "pass spools. PRINT3D then sends and starts it with no button to press, unless something is in the way (printer busy or "
        "offline, no matching spool, wrong printer model). Call printed_status a few seconds later and read last_send to tell the user "
        "how it went.",
        {{"spools",
          {{"type", "object"},
           {"description", "Optional. The spool for a filament: the filament's number from planned_spools as the key, a slot as printed_status lists it (A1 to A4, or 1A to 1D on a Creality) as the value, for example {\"0\": \"A3\"}. EXT names the external spool of a printer with one nozzle. On a printer with two nozzles, EXT L or EXT R names an external spool; it must be on the nozzle the filament was sliced for (nozzle in planned_spools)."},
           {"additionalProperties", text}}}});
    add("printed_pause", "POST", "/v1/printer/control", "Pauses the print that is running.", json::object(), json::array(), {{"action", "pause"}});
    add("printed_resume", "POST", "/v1/printer/control", "Resumes a paused print.", json::object(), json::array(), {{"action", "resume"}});
    add("printed_stop", "POST", "/v1/printer/control",
        "Stops the print that is running, for good: it cannot be resumed and the part is lost. Check with the user before calling it, unless they "
        "have just told you to stop it.", json::object(), json::array(), {{"action", "stop"}});
    add("printed_alerts", "POST", "/v1/printer/alerts",
        "Clears or ignores the printer's alerts in PRINT3D (the alerts are listed in printed_status, each with an id). clear hides one "
        "until the printer stops reporting it; ignore hides a minor one for good; clear_all clears every one. This only tidies "
        "PRINT3D: it fixes nothing on the printer, so tell the user what the alert said first.",
        {{"action", {{"type", "string"}, {"enum", json::array({"clear", "ignore", "clear_all"})}}},
         {"id", described("string", "The alert's id from printed_status. Not needed for clear_all.")}},
        json::array({"action"}));
    add("printed_light", "POST", "/v1/printer/light", "Turns the printer's light on or off.",
        {{"on", described("boolean", "true for on, false for off.")}}, json::array({"on"}));
    add("printed_set_spool_grams", "POST", "/v1/filament/grams",
        "Records how many grams are left on a spool in the user's filament library, for example after they weigh it or tell you. "
        "Name the spool by the slot it is loaded in. PRINT3D counts prints down from this number.",
        {{"slot", described("string", "The slot the spool is loaded in: A1 to A4 (1A to 1D on a Creality), or Ext for the holder.")},
         {"grams", described("number", "Grams of filament left on the spool.")}},
        json::array({"slot", "grams"}));
    return list;
}

// The names that can be picked right now: printers set up in printed, and the filaments and
// qualities that fit the chosen printer. GUI thread.
json choices_json()
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    json          out    = {{"printers", json::array()}, {"filaments", json::array()}, {"qualities", json::array()}};
    for (size_t i = 0; i < bundle.printers.size(); ++i) {
        const Preset& preset = bundle.printers.preset(i);
        if (preset.is_visible && !preset.is_default)
            out["printers"].push_back(preset.name);
    }
    for (size_t i = 0; i < bundle.filaments.size(); ++i) {
        const Preset& preset = bundle.filaments.preset(i);
        if (preset.is_visible && preset.is_compatible && !preset.is_default)
            out["filaments"].push_back(preset.name);
    }
    for (size_t i = 0; i < bundle.prints.size(); ++i) {
        const Preset& preset = bundle.prints.preset(i);
        if (preset.is_visible && preset.is_compatible && !preset.is_default)
            out["qualities"].push_back(preset.name);
    }
    out["chosen"] = {{"printer", bundle.printers.get_selected_preset_name()}, {"filaments", bundle.filament_presets}, {"quality", bundle.prints.get_selected_preset_name()}};
    return out;
}

// Not offered over a connection link: a file's path on this computer means nothing to an AI
// that runs somewhere else, and what is on the home network is nobody else's business.
bool only_here(const std::string& tool) { return tool == "printed_open_model" || tool == "printed_find_printers"; }

json said(const std::string& text, bool error)
{
    return {{"content", json::array({{{"type", "text"}, {"text", text}}})}, {"isError", error}};
}

bool listed(const json& names, const std::string& name)
{
    for (const json& n : names)
        if (n.is_string() && n.get<std::string>() == name)
            return true;
    return false;
}

} // namespace

PrintedApi& PrintedApi::get()
{
    // Never destroyed: its threads may still be answering when the app shuts down.
    static PrintedApi* api = new PrintedApi();
    return *api;
}

void PrintedApi::start()
{
    if (m_port != 0)
        return;
    // Before anything can ask: is the plan on, and is the connection the user made still there.
    ai_status();
    const std::string token = PrintedApiServer::new_token();
    // The printer's live video for printed's own pages: one JPEG after another for as long as
    // the page keeps the connection open.
    m_camera_key = PrintedApiServer::new_token();
    m_server.set_stream("/camera.mjpg", m_camera_key, "multipart/x-mixed-replace; boundary=frame",
                        [](const std::string&, const PrintedApiServer::Writer& write) {
                            std::uint64_t seen  = 0;
                            int           empty = 0;
                            while (empty < 20) { // twenty seconds with no picture: let the page ask again
                                const PrintedCamera::Frame f = PrintedCamera::get().wait_newer(seen, 1000);
                                if (!f.jpeg || f.number == seen) {
                                    ++empty;
                                    continue;
                                }
                                empty = 0;
                                seen  = f.number;
                                // One write per picture: its header, the picture and the line after it.
                                std::string part = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " + std::to_string(f.jpeg->size()) + "\r\n\r\n";
                                part.reserve(part.size() + f.jpeg->size() + 2);
                                part += *f.jpeg;
                                part += "\r\n";
                                if (!write(part))
                                    return;
                            }
                        });
    m_port = m_server.start(13720, token, [this](const std::string& method, const std::string& path, const std::string& body) {
        return handle(method, path, body);
    });
    if (m_port == 0) {
        BOOST_LOG_TRIVIAL(error) << "printed API: no port could be opened";
        return;
    }
    try {
        const fs::path file = api_file();
        fs::create_directories(file.parent_path());
        {
            boost::nowide::ofstream out(file.string(), std::ios::trunc);
            out << json{{"port", m_port}, {"token", token}}.dump();
        }
        boost::system::error_code ec;
        fs::permissions(file, fs::owner_read | fs::owner_write, ec);
        // What the connector may offer an AI app (see tool_list above).
        boost::nowide::ofstream tools((file.parent_path() / "tools.json").string(), std::ios::trunc);
        tools << json{{"tools", tool_list()}}.dump(-1, ' ', false, json::error_handler_t::replace);
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed API: could not write its key: " << e.what();
    }
}

Answer PrintedApi::handle(const std::string& method, const std::string& path, const std::string& body)
{
    json data = body.empty() ? json::object() : json::parse(body, nullptr, false);
    if (!data.is_object())
        return fail(400, "The request was not understood.");
    // Connecting an AI is part of the paid plan: without it the connector is told so in words
    // the AI can pass on.
    if (!plan_allowed() && path.rfind("/v1/", 0) == 0)
        return fail(402, "Connecting an AI is part of PRINT3D Pro, which is not turned on. Open PRINT3D, go to Settings, then PRINT3D Pro.");
    Answer out;

    if (method == "GET" && path == "/v1/status") {
        const bool ok = on_gui_wait([] {
            json j = {{"app", "printed"}, {"printer_set_up", PrintedHub::get().has_printer()}, {"send_window_open", PrintedHub::get().has_job()}};
            // Every saved printer by name; the live one is the one this status describes.
            j["printers"] = json::array();
            for (const json& saved : PrintedHub::get().saved_printers())
                j["printers"].push_back({{"name", saved.value("name", std::string())}, {"model", saved.value("model", std::string())}, {"live", saved.value("live", false)}});
            j["project"] = printed_plate_json(plater());
            j["chosen_spool"] = printed_easy_on() ? printed_easy_spool() : -1;
            j["settings"] = settings_json();
            if (!PrintedHub::get().last_send().is_null())
                j["last_send"] = PrintedHub::get().last_send();
            return answer(200, j);
        }, out, 10);
        if (!ok)
            return fail(503, BUSY);
        json j = json::parse(out.body, nullptr, false);
        const int chosen = j.is_object() ? j.value("chosen_spool", -1) : -1;
        if (j.is_object())
            j.erase("chosen_spool");
        if (j.is_object() && j.value("printer_set_up", false)) {
            const Answer p = ask_page("GET", "/api/state", "");
            j["printer"]   = short_printer(p.status == 200 ? json::parse(p.body, nullptr, false) : json());
            // Which spool each filament would print from if nobody chooses.
            if (j["project"].is_object() && j["project"].value("sliced", false)) {
                const Answer plan = ask_page("POST", "/desk/plan", j["project"]["filaments"].dump());
                const json   got  = plan.status == 200 ? json::parse(plan.body, nullptr, false) : json();
                if (got.is_object() && got.contains("spools"))
                    {
                    j["project"]["planned_spools"] = got["spools"];
                    for (json& plan_row : j["project"]["planned_spools"])
                        if (plan_row.is_object() && plan_row.contains("spool") && plan_row["spool"].is_string())
                            plan_row["spool"] = shown_slot(plan_row["spool"].get<std::string>());
                    // One filament and a spool chosen (printed_choose_spool, or Simple): the Send window prints from that
                    // spool, so the plan says so too. Matching by colour alone picked A3 for A4 when both were black.
                    json& rows = j["project"]["planned_spools"];
                    if (chosen >= 0 && rows.is_array() && rows.size() == 1 && rows[0].is_object()) {
                        const std::string want = chosen <= 3 ? shown_slot(std::string("A") + static_cast<char>('1' + chosen)) :
                                                 chosen == 255 ? "EXT R" : "EXT L";
                        auto take = [&](const json& list) {
                            if (list.is_array())
                                for (const json& a : list)
                                    if (a.value("slot", std::string()) == want || (want != "EXT R" && a.value("slot", std::string()) == "EXT" && chosen > 3)) {
                                        rows[0]["spool"]         = a.value("slot", want);
                                        rows[0]["spool_type"]    = a.value("type", std::string());
                                        rows[0]["spool_color"]   = a.contains("color") ? a["color"] : json();
                                        rows[0]["same_material"] = boost::algorithm::to_upper_copy(a.value("type", std::string())) ==
                                                                   boost::algorithm::to_upper_copy(rows[0].value("type", std::string()));
                                    }
                        };
                        take(j["printer"].value("spools", json::array()));
                        take(j["printer"].value("external_spools", json::array()));
                    }
                }
            }
        }
        return answer(200, j);
    }

    if (method == "GET" && path == "/v1/camera") {
        if (!PrintedHub::get().has_printer())
            return fail(409, "No printer is set up in PRINT3D yet.");
        // The camera may have been asleep: give it a few seconds to wake.
        PrintedCamera::Frame f = PrintedCamera::get().frame();
        for (int i = 0; i < 12 && !f.jpeg; ++i)
            f = PrintedCamera::get().wait_newer(f.number, 1000);
        if (!f.jpeg)
            return fail(503, f.note.empty() ? std::string("The camera has no picture yet.") : f.note);
        return answer(200, {{"jpeg_base64", wxBase64Encode(f.jpeg->data(), f.jpeg->size()).utf8_string()}});
    }

    if (method == "GET" && path == "/v1/window") {
        void* main_window = nullptr;
#ifdef __APPLE__
        if (wxGetApp().mainframe != nullptr)
            main_window = (void*) wxGetApp().mainframe->MacGetTopLevelWindowRef();
#elif defined(_WIN32)
        if (wxGetApp().mainframe != nullptr)
            main_window = (void*) wxGetApp().mainframe->GetHWND();
#endif
        const std::string jpeg = printed_window_jpeg(main_window);
        if (jpeg.empty())
            return fail(503, "PRINT3D's window is not on screen right now (it may be minimised or on another desktop).");
        return answer(200, {{"jpeg_base64", wxBase64Encode(jpeg.data(), jpeg.size()).utf8_string()}});
    }

    if (method == "GET" && path == "/v1/filament")
    {
        const Answer a   = ask_page("GET", "/api/library", "");
        json         lib = a.status == 200 ? json::parse(a.body, nullptr, false) : json();
        if (!lib.is_object() || !lib.contains("slots") || !lib["slots"].is_object())
            return a;
        json slots = json::object();
        for (const auto& [slot, id] : lib["slots"].items())
            slots[shown_slot(slot)] = id;
        lib["slots"] = std::move(slots);
        return answer(200, lib);
    }

    if (method == "POST" && path == "/v1/open") {
        const std::string given = data.value("path", std::string());
        fs::path          file(given);
        boost::system::error_code ec;
        const std::string ext = boost::algorithm::to_lower_copy(file.extension().string());
        if (given.empty() || !file.is_absolute())
            return fail(400, "Give the full path of the model file.");
        static const std::set<std::string> opens{".stl", ".3mf", ".step", ".stp", ".obj", ".glb", ".gltf", ".fbx"};
        if (opens.count(ext) == 0)
            return fail(400, "PRINT3D opens STL, 3MF, STEP, OBJ, GLB, glTF and FBX files.");
        if (!fs::is_regular_file(file, ec))
            return fail(404, "There is no file at " + given + ".");
        // A file with questions to ask (an older project, a part outside the plate) holds this open.
        const bool ok = on_gui_wait([file, ext] {
            Plater* p = plater();
            if (p == nullptr)
                return fail(503, BUSY);
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREPARE));
            const bool was_empty = p->model().objects.empty();
            const std::vector<size_t> added = p->load_files({file}, LoadStrategy::LoadModel);
            if (added.empty())
                return fail(422, "PRINT3D could not read that file as a 3D model.");
            if (was_empty && ext != ".3mf")
                p->set_project_name(_L("Untitled")); // a model on an empty plate names the project
            printed_name_untitled_project(p, file);
            return answer(200, {{"ok", true}, {"project", printed_plate_json(p)}});
        }, out, 90);
        return ok ? out : fail(503, "PRINT3D is asking the user something about that file. Have them answer it in PRINT3D.");
    }

    if (method == "POST" && path == "/v1/model") {
        // A model handed over as text: kept as a file among printed's own data, then opened as
        // any model file is.
        const std::string format  = boost::algorithm::to_lower_copy(data.value("format", std::string()));
        std::string content = data.contains("content") && data["content"].is_string() ? data["content"].get<std::string>() : std::string();
        // The slicer's OBJ reader drops a last line with no line break after it, and with it the
        // model's last triangle (seen 2026-12-03: an AI's coaster came in as 319 of 320). End it.
        if (!content.empty() && content.back() != '\n')
            content += '\n';
        if (format != "obj" && format != "stl")
            return fail(400, "Give the format: obj or stl.");
        if (content.size() < 40)
            return fail(400, "Give the model itself as text in content.");
        if (format == "obj" ? content.find("\nf ") == std::string::npos && content.rfind("f ", 0) != 0 : content.find("facet") == std::string::npos)
            return fail(400, format == "obj" ? "That is not an OBJ model: it has no 'f' lines." : "That is not an ASCII STL model: it has no facets.");
        std::string name;
        for (const char c : data.value("name", std::string("model")))
            if (name.size() < 48 && (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_'))
                name += c;
            else if (name.size() < 48 && c == ' ')
                name += '-';
        if (name.empty())
            name = "model";
        boost::system::error_code ec;
        const fs::path            dir = fs::path(data_dir()) / "printed" / "models";
        fs::create_directories(dir, ec);
        const fs::path file = dir / (name + "." + format);
        {
            boost::nowide::ofstream out_file(file.string(), std::ios::trunc | std::ios::binary);
            out_file << content;
            if (!out_file.good())
                return fail(500, "PRINT3D could not keep the model on this computer.");
        }
        const bool ok = on_gui_wait([file] {
            Plater* p = plater();
            if (p == nullptr)
                return fail(503, BUSY);
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREPARE));
            const std::vector<size_t> added = p->load_files({file}, LoadStrategy::LoadModel);
            if (added.empty())
                return fail(422, "PRINT3D could not read that as a 3D model. Check the format: every 'f' line must name corners that exist.");
            printed_name_untitled_project(p, file);
            return answer(200, {{"ok", true}, {"project", printed_plate_json(p)},
                                {"message", "The model is on the plate. Look at it with printed_look before slicing."}});
        }, out, 90);
        return ok ? out : fail(503, "PRINT3D is asking the user something about that model. Have them answer it in PRINT3D.");
    }

    if (method == "POST" && path == "/v1/slice") {
        const bool ok = on_gui_wait([] {
            Plater* p = plater();
            if (p == nullptr)
                return fail(503, BUSY);
            if (p->model().objects.empty())
                return fail(409, "There is nothing on the plate to slice. Open a model first.");
            if (p->is_background_process_slicing())
                return answer(200, {{"ok", true}, {"slicing", true}, {"message", "Already slicing. Check the status until the plate is sliced."}});
            // As the Slice button does (MainFrame, m_slice_btn): leave any open tool, then slice and
            // show the sliced view, so the bar knows which view is showing. From another page the
            // plate is opened first; already on it, the view changes once only.
            const wxString page = wxGetApp().mainframe->m_tabpanel->GetSelectedPageName();
            if (page != TAB_ID_PREPARE && page != TAB_ID_PREVIEW)
                wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREPARE));
            p->exit_gizmo();
            p->update(true, true);
            wxPostEvent(p, SimpleEvent(EVT_GLTOOLBAR_SLICE_PLATE));
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREVIEW));
            std::string message = "Slicing has started. Check the status until the plate is sliced.";
            // Draft layers are easy to slice a detailed model at without noticing (Ben, Dec 9).
            const DynamicPrintConfig cfg   = wxGetApp().preset_bundle->full_config();
            const auto*              layer = cfg.option<ConfigOptionFloat>("layer_height");
            if (layer != nullptr && layer->value >= 0.24 - 1e-6)
                message += " The quality is a draft one (" + wxGetApp().preset_bundle->prints.get_selected_preset_name() +
                           "): quick, with visible layers. If the model has fine detail, tell the user and offer a finer quality.";
            return answer(200, {{"ok", true}, {"slicing", true}, {"message", message}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/spool") {
        std::string name = boost::algorithm::to_upper_copy(kept_slot(data.value("slot", std::string())));
        if (!PrintedHub::get().has_printer())
            return fail(409, "No printer is set up in PRINT3D yet. The user adds one on the Printer tab.");
        // Right after printed_switch_printer the new printer has not said what is loaded yet: wait up to 10 s for it.
        json st;
        for (int tries = 0; tries < 20; ++tries) {
            const Answer p = ask_page("GET", "/api/state", "");
            st = p.status == 200 ? json::parse(p.body, nullptr, false) : json();
            const bool heard = st.is_object() && st.value("connected", false) &&
                               ((st.contains("ams") && st["ams"].is_array() && !st["ams"].empty()) ||
                                (st.contains("exts") && st["exts"].is_array() && !st["exts"].empty()));
            if (heard)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        if (!st.is_object())
            return fail(503, "The printer's state is not known yet. Try again in a few seconds.");
        int n = -1;
        json spool;
        if (name.size() == 2 && name[0] == 'A' && name[1] >= '1' && name[1] <= '4') {
            n = name[1] - '1';
            if (st.contains("ams") && st["ams"].is_array())
                for (const json& a : st["ams"])
                    if (boost::algorithm::to_upper_copy(a.value("slot", std::string())) == name)
                        spool = a;
        } else if (name == "EXT" || name == "EXTL" || name == "EXTR") {
            const json exts = st.contains("exts") && st["exts"].is_array() ? st["exts"] : json::array();
            for (const json& e : exts)
                if (name == "EXT" ? exts.size() == 1 : e.value("unit", 255) == (name == "EXTR" ? 255 : 254)) {
                    spool = e;
                    n     = e.value("unit", 255);
                }
            if (n < 0)
                return fail(400, exts.size() > 1 ? "This printer has two external spools: name EXT L or EXT R." : "This printer has one external spool: name it EXT.");
        } else
            return fail(400, "Name the slot as printed_status lists it: A1 to A4 (1A to 1D on a Creality), EXT, or EXT L / EXT R.");
        const std::string type = spool.is_object() ? spool.value("type", std::string()) : std::string();
        if (type.empty())
            return fail(409, "Nothing is loaded in " + data.value("slot", std::string()) + ". Pick a slot that has a spool in printed_status.");
        const json set = {{"set", "spool"}, {"value", n}, {"type", type}, {"color", spool.contains("color") && spool["color"].is_string() ? spool["color"] : json("")}};
        const bool ok = on_gui_wait([set, type] {
            // Exactly what picking this spool in Simple does: the nozzle, the material and the colour.
            printed_easy_message(set);
            return answer(200, {{"ok", true}, {"spool", set}, {"project", printed_plate_json(plater())},
                                {"message", "The plate will print from this spool (" + type + "). Slice the plate now."}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/print") {
        // Optional: {"spools": {"0": "A3"}}: the spool for a filament, by the filament's number.
        json picks = json::object();
        if (data.contains("spools") && data["spools"].is_object())
            for (const auto& [filament, slot] : data["spools"].items()) {
                std::string name = slot.is_string() ? boost::algorithm::to_upper_copy(kept_slot(slot.get<std::string>())) : std::string();
                boost::algorithm::erase_all(name, " ");
                const bool ext   = name == "EXTL" || name == "EXTR" || name == "EXT";
                const bool box   = name.size() == 2 && name[0] == 'A' && name[1] >= '1' && name[1] <= '4';
                const bool known = !filament.empty() && filament.find_first_not_of("0123456789") == std::string::npos && filament.size() <= 2;
                if (!known || (!ext && !box))
                    return fail(400, "Name spools like {\"0\": \"A3\"}: the filament's number from the status, and a slot from A1 "
                                     "to A4, or EXT for the external spool (EXT L / EXT R on a printer with two nozzles).");
                // On a one-nozzle printer the Send window takes any of the three for its one external spool.
                picks[filament] = ext ? (name == "EXTR" ? 255 : 254) : name[1] - '1';
            }
        const bool ok = on_gui_wait([picks] {
            Plater* p = plater();
            if (p == nullptr)
                return fail(503, BUSY);
            if (!PrintedHub::get().has_printer())
                return fail(409, "No printer is set up in PRINT3D yet. The user adds one on the Printer tab.");
            if (PrintedHub::get().has_job())
                return fail(409, "The Send To Printer window is already open in PRINT3D, waiting for the user.");
            const json plate = printed_plate_json(p);
            if (!plate.value("sliced", false))
                return fail(409, "The plate is not sliced yet. Slice it first.");
            if (printed_wrong_printer(p))
                return fail(409, "This file was sliced for " + plate.value("printer_model", std::string("another printer")) +
                                 ", not for the user's printer, so it can't be printed. Open the model itself and slice it.");
            // The user has told their AI to print; that is the confirmation. The window opens,
            // checks what it always checks, and sends by itself if nothing is in the way.
            PrintedHub::get().send_next_job_unasked(picks);
            wxPostEvent(p, SimpleEvent(EVT_GLTOOLBAR_PRINT_PLATE));
            return answer(200, {{"ok", true},
                                {"project", plate},
                                {"message", "PRINT3D is sending this to the printer now and will start it, unless something is in "
                                            "the way (printer busy or offline, no matching spool, wrong printer model). Check the "
                                            "status in a few seconds: last_send says how it went."}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/plate") {
        const std::string wanted = data.value("build_plate", std::string());
        const bool ok = on_gui_wait([wanted] {
            const std::string error = printed_set_build_plate(wanted);
            if (!error.empty())
                return fail(400, error);
            return answer(200, {{"ok", true}, {"project", printed_plate_json(plater())}, {"message", "The build plate is set. Slice the plate again before printing."}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/printer/switch") {
        const std::string wanted = boost::algorithm::to_lower_copy(data.value("printer", std::string()));
        const bool        force  = data.value("force", false);
        const bool ok = on_gui_wait([wanted, force] {
            std::string id, names;
            int         matches = 0;
            for (const json& saved : PrintedHub::get().saved_printers()) {
                const std::string name = saved.value("name", std::string());
                names += (names.empty() ? "" : ", ") + name;
                if (boost::algorithm::to_lower_copy(name) == wanted) {
                    id = saved.value("id", std::string());
                    ++matches;
                    if (saved.value("live", false))
                        return answer(200, {{"ok", true}, {"message", name + " is already the printer PRINT3D is connected to."}});
                }
            }
            if (matches == 0)
                return fail(404, "No saved printer has that name. The saved printers are: " + names + ".");
            if (matches > 1)
                return fail(409, "More than one saved printer has that name. The user can rename one in Settings.");
            const std::string error = PrintedHub::get().switch_printer(id, force);
            if (!error.empty())
                return fail(409, error);
            return answer(200, {{"ok", true}, {"message", "PRINT3D is connecting to that printer now. Call printed_status in a few seconds, "
                                                         "and slice again before printing: the plate was sliced for the other printer."}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "GET" && path == "/v1/find") {
        if (!on_gui_wait([] { PrintedHub::get().look_for_printers(); return answer(200, json::object()); }, out, 10))
            return fail(503, BUSY);
        // Printers repeat their notice every few seconds; give them time to be heard.
        std::this_thread::sleep_for(std::chrono::seconds(6));
        const bool ok = on_gui_wait([] {
            // Serial numbers stay inside printed.
            json list = json::array();
            for (const json& p : PrintedHub::get().found_printers())
                list.push_back({{"name", p.value("name", std::string())}, {"model", p.value("model", std::string())},
                                {"address", p.value("host", std::string())}, {"lan_only", p.value("lan_only", false)}});
            return answer(200, {{"printers", list}});
        }, out, 10);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "GET" && path == "/v1/choices") {
        const bool ok = on_gui_wait([] { return answer(200, choices_json()); }, out, 10);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/printer-preset") {
        const std::string name = data.value("printer", std::string());
        const bool ok = on_gui_wait([name] {
            Plater* p   = plater();
            Tab*    tab = wxGetApp().get_tab(Preset::TYPE_PRINTER);
            if (p == nullptr || tab == nullptr)
                return fail(503, BUSY);
            if (p->is_background_process_slicing())
                return fail(409, "PRINT3D is slicing. Try again when it has finished.");
            const json have = choices_json();
            if (!listed(have["printers"], name))
                return answer(400, {{"error", "There is no printer by that name in PRINT3D. Use one of the names in printers."}, {"printers", have["printers"]}});
            printed_easy_before_switch();
            const bool switched = tab->select_preset(name);
            if (switched)
                p->on_config_change(wxGetApp().preset_bundle->full_config());
            printed_easy_after_switch();
            if (!switched)
                return fail(409, "PRINT3D did not switch the printer.");
            return answer(200, {{"ok", true}, {"settings", settings_json()}, {"project", printed_plate_json(p)},
                                {"message", "Printer set. The filament and quality were switched to ones that fit it. Slice the plate again before printing."}});
        }, out, 30);
        return ok ? out : fail(503, "PRINT3D is asking the user something about unsaved settings. Have them answer it in PRINT3D.");
    }

    if (method == "POST" && path == "/v1/filament-preset") {
        const std::string name   = data.value("filament", std::string());
        const int         number = data.contains("number") && data["number"].is_number_integer() ? data["number"].get<int>() : 0;
        const bool ok = on_gui_wait([name, number] {
            Plater* p   = plater();
            Tab*    tab = wxGetApp().get_tab(Preset::TYPE_FILAMENT);
            if (p == nullptr || tab == nullptr)
                return fail(503, BUSY);
            if (p->is_background_process_slicing())
                return fail(409, "PRINT3D is slicing. Try again when it has finished.");
            PresetBundle& bundle = *wxGetApp().preset_bundle;
            const json    have   = choices_json();
            if (!listed(have["filaments"], name))
                return answer(400, {{"error", "There is no filament by that name for this printer. Use one of the names in filaments."}, {"filaments", have["filaments"]}});
            if (number < 0 || number >= static_cast<int>(bundle.filament_presets.size()))
                return fail(400, "This project has " + std::to_string(bundle.filament_presets.size()) + " filament(s); count from 0.");
            const std::string error = printed_set_filament(number, name);
            if (!error.empty())
                return fail(409, error);
            return answer(200, {{"ok", true}, {"settings", settings_json()}, {"message", "Filament set. Slice the plate again before printing."}});
        }, out, 30);
        return ok ? out : fail(503, "PRINT3D is asking the user something about unsaved settings. Have them answer it in PRINT3D.");
    }

    if (method == "POST" && path == "/v1/quality") {
        const std::string name = data.value("quality", std::string());
        const bool ok = on_gui_wait([name] {
            Plater* p = plater();
            Tab*    tab = wxGetApp().get_tab(Preset::TYPE_PRINT);
            if (p == nullptr || tab == nullptr)
                return fail(503, BUSY);
            const json have = settings_json();
            bool       known = false;
            for (const json& q : have["qualities"])
                known = known || q.get<std::string>() == name;
            if (!known)
                return answer(400, {{"error", "There is no quality by that name for this printer. Use one of the names in qualities."}, {"qualities", have["qualities"]}});
            printed_easy_before_switch();
            const bool switched = tab->select_preset(name);
            printed_easy_after_switch(true);
            if (!switched)
                return fail(409, "PRINT3D did not switch the quality.");
            return answer(200, {{"ok", true}, {"settings", settings_json()}, {"message", "Quality set. Slice the plate again before printing."}});
        }, out, 30);
        return ok ? out : fail(503, "PRINT3D is asking the user something about unsaved settings. Have them answer it in PRINT3D.");
    }

    if (method == "POST" && path == "/v1/supports") {
        if (!data.contains("on") || !data["on"].is_boolean())
            return fail(400, "Say on: true or on: false.");
        const bool        on   = data["on"].get<bool>();
        const std::string kind = boost::algorithm::to_lower_copy(data.value("kind", std::string()));
        const bool ok = on_gui_wait([on, kind] {
            Plater* p = plater();
            Tab*    tab = wxGetApp().get_tab(Preset::TYPE_PRINT);
            if (p == nullptr || tab == nullptr)
                return fail(503, BUSY);
            DynamicPrintConfig& cfg = wxGetApp().preset_bundle->prints.get_edited_preset().config;
            cfg.set_key_value("enable_support", new ConfigOptionBool(on));
            if (on && !kind.empty())
                cfg.set_key_value("support_type", new ConfigOptionEnum<SupportType>(kind.find("tree") != std::string::npos ? stTreeAuto : stNormalAuto));
            tab->update_dirty();
            tab->reload_config();
            p->on_config_change(wxGetApp().preset_bundle->full_config());
            p->update();
            return answer(200, {{"ok", true}, {"settings", settings_json()}, {"message", "Supports changed. Slice the plate again before printing."}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && (path == "/v1/arrange" || path == "/v1/clear")) {
        const bool clear = path == "/v1/clear";
        const bool ok = on_gui_wait([clear] {
            Plater* p = plater();
            if (p == nullptr)
                return fail(503, BUSY);
            if (p->is_background_process_slicing())
                return fail(409, "PRINT3D is slicing. Try again when it has finished.");
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PREPARE));
            if (clear) {
                p->delete_all_objects_from_model();
                // An empty plate is a new project: the next model names it, not the last one (Ian, 2026-12-12: cubes went out as NBA_Ball_V1).
                p->set_project_name(_L("Untitled"));
            }
            else if (p->model().objects.empty())
                return fail(409, "There is nothing on the plate to arrange.");
            else
                p->arrange();
            return answer(200, {{"ok", true}, {"project", printed_plate_json(p)}});
        }, out, 20);
        return ok ? out : fail(503, BUSY);
    }

    if (method == "POST" && path == "/v1/printer/control") {
        const std::string action = data.value("action", std::string());
        if (action != "pause" && action != "resume" && action != "stop")
            return fail(400, "Ask for pause, resume or stop.");
        return ask_page("POST", "/api/control", json{{"action", action}}.dump());
    }

    if (method == "POST" && path == "/v1/printer/alerts") {
        // Hides alerts in printed, as its Alerts panel does. Nothing is sent to the printer.
        const std::string action = data.value("action", std::string());
        if (action != "clear" && action != "ignore" && action != "clear_all")
            return fail(400, "Ask for clear, ignore or clear_all.");
        return ask_page("POST", "/api/alerts", json{{"action", action}, {"id", data.value("id", std::string())}}.dump());
    }

    if (method == "POST" && path == "/v1/filament/grams") {
        if (!data.contains("grams") || !data["grams"].is_number() || data.value("slot", std::string()).empty())
            return fail(400, "Give the slot (A1 to A4, or Ext) and the grams left.");
        return ask_page("POST", "/api/library", json{{"action", "grams"}, {"slot", kept_slot(data.value("slot", std::string()))}, {"grams", data["grams"]}}.dump());
    }

    if (method == "POST" && path == "/v1/printer/light")
        return ask_page("POST", "/api/light", json{{"on", data.value("on", true)}}.dump());

    return fail(404, "PRINT3D has no such request.");
}

std::string PrintedApi::link_tools()
{
    json out = json::array();
    for (const json& t : tool_list())
        if (!only_here(t.value("name", std::string())))
            out.push_back({{"name", t["name"]}, {"description", t["description"]}, {"inputSchema", t["inputSchema"]}, {"annotations", t["annotations"]}});
    return out.dump(-1, ' ', false, json::error_handler_t::replace);
}

// The same steps as the connector on this computer (PrintedMcp.cpp, run_tool), without the
// trip through the local port.
std::string PrintedApi::link_call(const std::string& tool, const std::string& args)
{
    json result = said("PRINT3D has no tool called " + tool.substr(0, 64) + ".", true);
    for (const json& t : tool_list()) {
        if (t.value("name", std::string()) != tool || only_here(tool))
            continue;
        // Settings shows the account, the pairing code for a phone and new links: not for an app on somebody else's servers.
        if (tool == "printed_look") {
            Answer     where;
            const bool known = on_gui_wait([] { return answer(wxGetApp().mainframe != nullptr && wxGetApp().mainframe->m_tabpanel != nullptr &&
                                                              wxGetApp().mainframe->m_tabpanel->GetSelectedPageName() != TAB_ID_PRINTED_SETTINGS ? 200 : 403, json::object()); }, where, 6);
            if (!known || where.status != 200) {
                result = said("PRINT3D's Settings are open, and they are not shown over a link. Ask the user to go to another page.", true);
                break;
            }
        }
        const std::string method = t.value("method", std::string("GET"));
        json              body   = json::parse(args, nullptr, false);
        if (!body.is_object())
            body = json::object();
        // What the AI passed, with anything the tool always sends laid over it.
        if (t.contains("body") && t["body"].is_object())
            for (const auto& [key, value] : t["body"].items())
                body[key] = value;
        const Answer a    = handle(method, t.value("path", std::string()), method == "POST" ? body.dump(-1, ' ', false, json::error_handler_t::replace) : std::string());
        const bool   ok   = a.status >= 200 && a.status < 300;
        const json   got  = json::parse(a.body, nullptr, false);
        const std::string image = t.value("image", std::string());
        if (!image.empty() && ok && got.is_object() && got.contains(image) && got[image].is_string())
        {
            result = {{"content", json::array({{{"type", "image"}, {"data", got[image]}, {"mimeType", "image/jpeg"}}})}, {"isError", false}};
            if (t.contains("image_note") && t["image_note"].is_string())
                result["content"].push_back({{"type", "text"}, {"text", t["image_note"]}});
        }
        else if (got.is_object() && got.contains("error") && got["error"].is_string())
            result = said(got["error"].get<std::string>(), !ok);
        else
            result = said(got.is_discarded() ? std::string("PRINT3D gave an answer that could not be read.") : got.dump(1, ' ', false, json::error_handler_t::replace), !ok || got.is_discarded());
        break;
    }
    return result.dump(-1, ' ', false, json::error_handler_t::replace);
}

// The phone app away from home. Its screens are the same pages as at home, run by the same
// hub logic (hubcore.js), so most of what it asks is one of those pages' own requests ("api"),
// answered by this computer's pages: the printer as this computer sees it, and this computer's
// filament library (one library, shared). Only the requests the phone's screens make are let
// through. Nothing here sends a file or starts a print: the phone has no Upload.
std::string PrintedApi::phone_ask(const std::string& what, const std::string& args)
{
    auto out = [](bool ok, const json& data, const std::string& error = {}) {
        json j = {{"ok", ok}};
        if (!data.is_null())
            j["data"] = data;
        if (!error.empty())
            j["error"] = error;
        return j.dump(-1, ' ', false, json::error_handler_t::replace);
    };
    if (!plan_allowed())
        return out(false, json(), "pro");
    json a = json::parse(args, nullptr, false);
    if (!a.is_object())
        a = json::object();
    if (what == "api") {
        static const std::set<std::string> gets  = {"/api/state", "/api/settings", "/api/library", "/api/alerts", "/api/alerts/ignored", "/api/stats", "/api/jobs", "/api/filament", "/desk/uses"};
        static const std::set<std::string> posts = {"/api/control", "/api/light", "/api/speed", "/api/move", "/api/library", "/api/alerts", "/api/settings", "/api/filament"};
        const std::string method = a.value("method", std::string("GET"));
        std::string       path   = a.value("path", std::string());
        path = path.substr(0, path.find('?'));
        const bool allowed = (method == "GET" && gets.count(path)) || (method == "POST" && posts.count(path));
        if (!allowed)
            return out(false, json(), "not_allowed");
        const std::string body = a.contains("body") && a["body"].is_string() ? a["body"].get<std::string>() : std::string();
        if (body.size() > 32 * 1024)
            return out(false, json(), "too_large");
        const PrintedApiServer::Answer r = ask_page(method, path, method == "POST" ? body : std::string());
        return out(r.status >= 200 && r.status < 300, json{{"status", r.status}, {"body", r.body}});
    }
    if (what == "camera" && a.contains("w")) {
        // Live view away from home: the newest picture after the one the phone already has (waiting up to
        // a second for it), made phone-sized so a minute of watching stays around 10 MB of mobile data.
        if (!PrintedHub::get().has_printer())
            return out(false, json(), "No printer is set up in PRINT3D yet.");
        const std::uint64_t after = a.contains("after") && a["after"].is_number_unsigned() ? a["after"].get<std::uint64_t>() : 0;
        const int           w     = std::max(160, std::min(1280, a["w"].is_number_integer() ? a["w"].get<int>() : 640));
        PrintedCamera::Frame f = PrintedCamera::get().frame();
        for (int i = 0; i < 12 && !f.jpeg; ++i) // the camera may have been asleep
            f = PrintedCamera::get().wait_newer(f.number, 1000);
        if (f.jpeg && f.number <= after) {
            PrintedCamera::Frame g = PrintedCamera::get().wait_newer(after, 1500);
            if (g.jpeg)
                f = g;
        }
        if (!f.jpeg)
            return out(false, json(), f.note.empty() ? std::string("The camera has no picture yet.") : f.note);
        std::string jpeg = *f.jpeg;
        wxImage     img;
        wxMemoryInputStream in(jpeg.data(), jpeg.size());
        if (img.LoadFile(in, wxBITMAP_TYPE_JPEG) && img.IsOk() && img.GetWidth() > w) {
            img.Rescale(w, std::max(1, img.GetHeight() * w / img.GetWidth()), wxIMAGE_QUALITY_BILINEAR);
            img.SetOption(wxIMAGE_OPTION_QUALITY, 70);
            wxMemoryOutputStream o;
            if (img.SaveFile(o, wxBITMAP_TYPE_JPEG)) {
                std::string shrunk(o.GetSize(), '\0');
                o.CopyTo(shrunk.data(), shrunk.size());
                jpeg = std::move(shrunk);
            }
        }
        return out(true, json{{"jpeg_base64", wxBase64Encode(jpeg.data(), jpeg.size()).utf8_string()}, {"n", f.number}});
    }
    if (what == "camera") {
        const PrintedApiServer::Answer r   = handle("GET", "/v1/camera", "");
        const json                     got = json::parse(r.body, nullptr, false);
        if (r.status == 200 && got.is_object() && got.contains("jpeg_base64") && got["jpeg_base64"].is_string())
            return out(true, json{{"jpeg_base64", got["jpeg_base64"]}});
        return out(false, json(), got.is_object() && got.contains("error") && got["error"].is_string() ? got["error"].get<std::string>() : std::string("camera"));
    }
    if (what == "printers" || what == "switch" || what == "ai" || what == "cards") {
        PrintedApiServer::Answer r;
        const bool ran = on_gui_wait([this, what, a]() -> PrintedApiServer::Answer {
            if (what == "printers")
                return answer(200, json{{"printers", PrintedHub::get().saved_printers(true)}, {"limit", PrintedHub::get().printer_limit()}});
            if (what == "ai")
                return answer(200, ai_status());
            // The phone's Printers card while away: what every printer here is doing, as Home shows it (Dec 14).
            if (what == "cards")
                return answer(200, json{{"cards", PrintedHub::get().cards_for_phone()}});
            const std::string why = PrintedHub::get().switch_printer(a.value("id", std::string()), a.value("force", false));
            return why.empty() ? answer(200, json{{"ok", true}}) : fail(409, why);
        }, r, 10);
        if (!ran)
            return out(false, json(), "busy");
        const json got = json::parse(r.body, nullptr, false);
        if (r.status != 200)
            return out(false, json(), got.is_object() && got.contains("error") && got["error"].is_string() ? got["error"].get<std::string>() : std::string("failed"));
        return out(true, got);
    }
    return out(false, json(), "unknown");
}

std::string PrintedApi::camera_url() const
{
    return m_port != 0 ? "http://127.0.0.1:" + std::to_string(m_port) + "/camera.mjpg?k=" + m_camera_key : std::string();
}

bool PrintedApi::plan_allowed() const { return !printed_paid_gate || m_plan_ok.load(); }

// Only ever turns the old stand-in off (Cancel on a computer that had it); Pro comes from the account.
void PrintedApi::start_plan(bool on)
{
    set_flag(PLAN_ON, false);
    m_plan_ok = on && PrintedAccount::get().pro();
}

// GUI thread. Besides reporting, this keeps the connection the user made: when printed's entry
// has gone from Claude's file (Claude saving its own copy over it, or the app having moved),
// it is put back. Only Disconnect takes it out for good.
json PrintedApi::ai_status()
{
    json                      status = {{"api", m_port != 0}, {"claude_installed", false}, {"claude_connected", false}};
    boost::system::error_code ec;
    const fs::path            file      = claude_config();
    const bool                installed = fs::is_directory(file.parent_path(), ec);
    status["claude_installed"] = installed;

    json             config;
    const ConfigRead read   = installed ? read_claude_config(file, config) : ConfigRead::Missing;
    bool             has    = read == ConfigRead::Ok && has_connector(config);
    bool             wanted = flag(WANT_CLAUDE);
    if (has && !wanted) {
        // Connected by an earlier printed, before it kept its own note. Whoever was connected
        // before the plan existed keeps what they had.
        set_flag(WANT_CLAUDE, true);
        wanted = true;
    }
    // On only while the signed-in account has PRINT3D Pro. (PLAN_ON, the stand-in from before
    // billing opened, no longer turns Pro on: with it, a fresh install found Claude's old entry and
    // gave itself Pro with no account, Dec 12.)
    m_plan_ok = PrintedAccount::get().pro();
    if (wanted && installed && plan_allowed() && read != ConfigRead::Unreadable && !connector_current(config)) {
        put_connector(config);
        const bool back = write_claude_config(file, config);
        BOOST_LOG_TRIVIAL(warning) << "printed: its entry in Claude's settings was " << (has ? "out of date" : "gone") << (back ? "; put back" : "; could not be put back");
        // Claude starts the connector only when it opens, so a restored entry needs Claude reopened.
        status["claude_restored"] = back && !has;
        has = back || has;
    }
    // An unreadable file says nothing either way: go by what the user last chose.
    status["claude_connected"] = installed && plan_allowed() && (has || (wanted && read == ConfigRead::Unreadable));
    status["plan"] = {{"gate", printed_paid_gate}, {"allowed", plan_allowed()}, {"price", printed_plan_price}, {"beta_price", printed_plan_beta_price},
                      {"local", flag(PLAN_ON) && !PrintedAccount::get().pro()}};
    status["account"] = PrintedAccount::get().shown();
    return status;
}

std::string PrintedApi::connect_claude()
{
    if (!plan_allowed())
        return "Get PRINT3D Pro first, then connect.";
    try {
        boost::system::error_code ec;
        const fs::path            file = claude_config();
        if (!fs::is_directory(file.parent_path(), ec))
            return "Claude was not found on this computer. Install the Claude desktop app, open it once, then connect.";
        json config;
        if (read_claude_config(file, config) == ConfigRead::Unreadable)
            return "Claude's settings file could not be read, so PRINT3D left it alone.";
        if (fs::exists(file, ec)) {
            // One copy of the file as it was before printed first touched it.
            const fs::path backup = fs::path(file.string() + ".before-printed");
            if (!fs::exists(backup, ec))
                fs::copy_file(file, backup, ec);
        }
        put_connector(config);
        if (!write_claude_config(file, config))
            return "Claude's settings file could not be saved.";
        set_flag(WANT_CLAUDE, true);
        return {};
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed: could not connect Claude: " << e.what();
        return "Claude's settings file could not be changed.";
    }
}

std::string PrintedApi::disconnect_claude()
{
    try {
        // Cleared first: from here on a missing entry is what the user wants.
        set_flag(WANT_CLAUDE, false);
        const fs::path file = claude_config();
        json           config;
        const ConfigRead read = read_claude_config(file, config);
        if (read == ConfigRead::Unreadable)
            return "Claude's settings file could not be read, so PRINT3D left it alone.";
        if (read == ConfigRead::Missing || !has_connector(config))
            return {};
        config["mcpServers"].erase(CONNECTOR_KEY);
        config["mcpServers"].erase(OLD_CONNECTOR_KEY);
        return write_claude_config(file, config) ? std::string() : std::string("Claude's settings file could not be saved.");
    } catch (const std::exception&) {
        return "Claude's settings file could not be changed.";
    }
}

} // namespace GUI
} // namespace Slic3r
