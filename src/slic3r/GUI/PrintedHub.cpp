#include "PrintedHub.hpp"
#include "PrintedHelper.hpp"
#include "PrintedTheme.hpp"
#include "Widgets/StateColor.hpp"

#include "slic3r/Utils/PrintedFinder.hpp"

#include "GUI.hpp"
#include "PrintedAccount.hpp"
#include "PrintedApi.hpp"
#include "PrintedEasy.hpp"
#include "Plater.hpp"
#include "GUI_App.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "MainFrame.hpp"
#include "slic3r/Utils/Http.hpp"
#include "PrintedPolicy.hpp"
#include "PrintedUpdate.hpp"
#include "PrintedSend.hpp"
#include "Widgets/WebView.hpp"
#include "slic3r/Utils/PrintedCamera.hpp"
#include "slic3r/Utils/PrintedKeychain.hpp"
#include "slic3r/Utils/PrintedK2Link.hpp"
#include "slic3r/Utils/PrintedLink.hpp"
#include "slic3r/Utils/PrintedUpload.hpp"

#include "libslic3r/Utils.hpp"
#include "libslic3r/calib.hpp"
#include "libslic3r/Print.hpp"

#include <boost/algorithm/string.hpp>
#include <boost/asio.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/nowide/fstream.hpp>

#include <algorithm>
#include <climits>
#include <ctime>
#include <map>
#include <cstdlib>
#include <vector>
#include <cstddef>
#include <wx/app.h>
#include <wx/time.h>
#include <wx/utils.h>
#include <wx/clipbrd.h>
#include <wx/stdpaths.h>
#include <wx/colour.h>
#include <wx/sizer.h>
#include <wx/string.h>
#include <wx/webview.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <random>
#include <set>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iterator>
#include <memory>
#include <thread>
#include <utility>

namespace Slic3r {
namespace GUI {

using json = nlohmann::json;
namespace fs = boost::filesystem;

void printed_open_chat(wxWindow* parent); // MainFrame.cpp: Chat With Us in its own window

namespace {

fs::path data_file() { return fs::path(data_dir()) / "printed" / "printer.json"; }

std::string text_of(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string trimmed(std::string s)
{
    const char* ws = " \t\r\n";
    s.erase(0, s.find_first_not_of(ws));
    s.erase(s.find_last_not_of(ws) + 1);
    return s;
}

const char* state_name(PrintedLink::State s)
{
    switch (s) {
    case PrintedLink::State::Connecting: return "connecting";
    case PrintedLink::State::Connected: return "connected";
    case PrintedLink::State::Failed: return "failed";
    default: return "idle";
    }
}

// What is kept per printer: the connection, and the parts of the pages' saved data that
// belong to one printer (its name, its hours and prints, its alerts). The filament library is
// shared by every printer.
const char* const PRINTER_KEYS[] = {"host", "code", "serial", "pin", "cam_pin", "model", "ams"};
const char* const PRINTER_STORE[] = {"settings", "stats", "alerts", "slots", "calruns"}; // calruns: when each calibration last ran on this printer

std::string secret_name(const std::string& id) { return "printer-access-code-" + id; }

// Runs `fn` on the GUI thread. The link's callbacks arrive on its own thread.
template<class F> void on_gui(F&& fn)
{
    if (wxTheApp != nullptr)
        wxTheApp->CallAfter(std::forward<F>(fn));
}

} // namespace

PrintedHub& PrintedHub::get()
{
    // Never destroyed: the link's thread may still be delivering when the app shuts down.
    static PrintedHub* hub = new PrintedHub();
    return *hub;
}

PrintedHub::PrintedHub()
{
    load();
    // Two links, one for Bambu printers and one for a K2; only the one the live printer uses is
    // heard, so a link being stopped can never mark the other one's connection as down.
    auto callbacks = [this](bool k2) {
        PrintedLink::Callbacks cb;
        cb.on_state = [this, k2](PrintedLink::State s, const std::string& error) {
            on_gui([this, k2, name = std::string(state_name(s)), error] {
                if (k2 != is_k2())
                    return;
                m_state = name;
                m_error = error;
                if (name == "connected")
                    m_fails = 0;
                else if (name == "failed")
                    look_again();
                broadcast({{"type", "link"}, {"link", link_json()}});
            });
        };
        cb.on_report = [this, k2](const std::string& text) {
            on_gui([this, k2, text] {
                if (k2 != is_k2())
                    return;
                if (!m_moved_from.empty()) {
                    // Not before the printer at the new address has said who it is.
                    if (++m_unsure > 10) {
                        m_not_there.push_back(text_of(m_data, "host"));
                        back_to_old_address();
                    }
                    return;
                }
                broadcast({{"type", "report"}, {"text", text}});
                sport_when_printing(text);
                plate_from_printer(text);
            });
        };
        cb.on_serial = [this, k2](const std::string& serial) {
            on_gui([this, k2, serial] {
                if (k2 != is_k2())
                    return;
                if (!m_moved_from.empty()) {
                    if (text_of(m_data, "serial") != serial) {
                        // Another printer of the same model lives there.
                        m_not_there.push_back(text_of(m_data, "host"));
                        back_to_old_address();
                        return;
                    }
                    m_moved_from.clear();
                    save();
                    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
                }
                if (text_of(m_data, "serial") != serial) {
                    m_data["serial"] = serial;
                    save();
                    // A printer printed has known before: its hours, prints and name come back
                    // (from this computer, or its name from the account).
                    if (recall())
                        restart_pages();
                    else
                        printer_names_heard();
                }
            });
        };
        cb.on_pin = [this](const std::string& pin) {
            on_gui([this, pin] {
                m_data["pin"] = pin;
                save();
            });
        };
        return cb;
    };
    m_link = std::make_unique<PrintedLink>(callbacks(false));
    m_k2   = std::make_unique<PrintedK2Link>(callbacks(true));
}

void PrintedHub::load()
{
    m_data = json::object();
    try {
        boost::nowide::ifstream in(data_file().string());
        if (in.good()) {
            json j = json::parse(in, nullptr, false);
            if (j.is_object())
                m_data = std::move(j);
        }
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(warning) << "printed: could not read the saved printer: " << e.what();
    }
    // The access code lives in the system's password store when it could be put there
    // (see save()); the file then only says so.
    if (text_of(m_data, "code").empty() && m_data.value("code_stored", false)) {
        std::string code;
        if (printed_secret_get("printer-access-code", code)) {
            m_data["code"] = code;
            m_stored_code  = code;
            BOOST_LOG_TRIVIAL(info) << "printed: the access code was read from the password store";
        }
        else {
            m_code_unread = true;
            BOOST_LOG_TRIVIAL(warning) << "printed: the saved access code could not be read back; the printer will need connecting again.";
        }
    }
    if (!m_data.contains("parked") || !m_data["parked"].is_array())
        m_data["parked"] = json::array();
    for (json& other : m_data["parked"]) {
        std::string code;
        // Also without the flag: a printer brought back at sign-in by an earlier build kept its code in the store but lost the flag.
        if (other.is_object() && text_of(other, "code").empty() && !text_of(other, "id").empty() && !printed_is_creality(text_of(other, "model")) &&
            printed_secret_get(secret_name(text_of(other, "id")), code) && !code.empty()) {
            other["code"] = code;
            m_parked_codes[text_of(other, "id")] = code;
        }
    }
    // A printer saved with an access code is a Bambu Lab one: a Creality model on it is a mistake (an X2D saved
    // as a K2, Dec 12). The model is cleared, and the Printer page asks which printer it is; the code stays.
    auto heal = [](json& p) {
        if (p.is_object() && (!text_of(p, "code").empty() || p.value("code_stored", false)) && printed_is_creality(text_of(p, "model"))) {
            BOOST_LOG_TRIVIAL(warning) << "printed: a printer with an access code was saved as " << text_of(p, "model") << "; model cleared";
            p.erase("model");
        }
    };
    heal(m_data);
    for (json& other : m_data["parked"])
        heal(other);
    if (!m_data.contains("store") || !m_data["store"].is_object())
        m_data["store"] = json::object();
    if (!m_data.contains("prefs") || !m_data["prefs"].is_object())
        m_data["prefs"] = json::object();
    // No library here but spools remembered from an account (a sign-out by an earlier build): forget them, so a
    // page saving the empty library can never tell the account they were all deleted; the next sign-in joins afresh.
    if (text_of(m_data["store"], "library").empty() && m_data.contains("libsync"))
        m_data.erase("libsync");
    // Before printed kept more than one printer, the slots sat inside the shared library. They
    // go to the printer they were made on: the X2D if there is one (they name its A1 to A4).
    if (!m_data["store"].contains("slots")) {
        json library = json::parse(text_of(m_data["store"], "library"), nullptr, false);
        if (library.is_object() && library.contains("slots") && library["slots"].is_object() && !library["slots"].empty()) {
            const json mine = {{"slots", library["slots"]}, {"snap", library.contains("snap") ? library["snap"] : json::object()}};
            json* target = &m_data["store"];
            if (text_of(m_data, "model") != "x2d")
                for (json& other : m_data["parked"])
                    if (text_of(other, "model") == "x2d") {
                        if (!other.contains("store") || !other["store"].is_object())
                            other["store"] = json::object();
                        target = &other["store"];
                        break;
                    }
            if (!target->contains("slots"))
                (*target)["slots"] = mine.dump();
            library.erase("slots");
            library.erase("snap");
            m_data["store"]["library"] = library.dump();
        }
    }
}

void PrintedHub::save() const
{
    try {
        const fs::path file = data_file();
        fs::create_directories(file.parent_path());
        {
            // The access code goes to the system's password store, and stays out of the file,
            // whenever the store takes it and gives it back. Otherwise it is kept in the file as before.
            json              on_disk = m_data;
            const std::string code    = text_of(m_data, "code");
            if (code.empty()) {
                if (m_code_unread) // it is there but could not be read this time: leave it for the next start
                    on_disk["code_stored"] = true;
                else {
                    printed_secret_forget("printer-access-code");
                    // Forgotten here too. Going to a printer without a code and back, the code was taken for still stored,
                    // was not stored again, and was gone at the next start (2026-12-07).
                    m_stored_code.clear();
                    on_disk.erase("code_stored");
                }
            } else if (code == m_stored_code || printed_secret_set("printer-access-code", code)) {
                m_stored_code = code;
                on_disk.erase("code");
                on_disk["code_stored"] = true;
            } else
                on_disk.erase("code_stored");
            // The other printers' codes go to the password store the same way, one entry each.
            if (on_disk.contains("parked") && on_disk["parked"].is_array())
                for (json& other : on_disk["parked"]) {
                    const std::string id = text_of(other, "id"), theirs = text_of(other, "code");
                    if (id.empty() || theirs.empty())
                        continue;
                    const auto kept = m_parked_codes.find(id);
                    if ((kept != m_parked_codes.end() && kept->second == theirs) || printed_secret_set(secret_name(id), theirs)) {
                        m_parked_codes[id] = theirs;
                        other.erase("code");
                        other["code_stored"] = true;
                    } else
                        other.erase("code_stored");
                }
            boost::nowide::ofstream out(file.string(), std::ios::trunc);
            out << on_disk.dump(1, ' ', false, json::error_handler_t::replace);
        }
        // The file may hold the printer's access code (when the password store did not take it): readable by this user only.
        boost::system::error_code ec;
        fs::permissions(file, fs::owner_read | fs::owner_write, ec);
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed: could not save the printer: " << e.what();
    }
}

// A K2 has no access code: its address is enough.
bool PrintedHub::configured() const { return !text_of(m_data, "host").empty() && (!text_of(m_data, "code").empty() || is_k2()); }

void PrintedHub::connect()
{
    m_started = true;
    // The camera is the same printer on another port; it remembers its own certificate.
    watch_camera();
    if (is_k2()) {
        m_link->stop();
        const PrintedModel* model = printed_model(printer_model());
        m_k2->start(text_of(m_data, "host"), model->usr_data, std::string(model->family) != "Ender-3V3");
        return;
    }
    m_k2->stop();
    m_link->start(text_of(m_data, "host"), text_of(m_data, "code"), text_of(m_data, "serial"), text_of(m_data, "pin"));
}

// The camera is the same printer on another port. The X1, P2, H2 and X2D send video; the A1 and P1
// send pictures (PrintedCamera).
void PrintedHub::watch_camera()
{
    const std::string host = text_of(m_data, "host");
    if (is_k2()) {
        PrintedCamera::get().configure_k2(host);
        return;
    }
    PrintedCamera::get().configure(host, text_of(m_data, "code"), text_of(m_data, "cam_pin"), [this, host](const std::string& pin) {
        on_gui([this, host, pin] {
            if (text_of(m_data, "host") != host)
                return;
            m_data["cam_pin"] = pin;
            save();
        });
    }, printed_model(printer_model()) == nullptr || printed_model(printer_model())->pictures);
}

// ---- more than one printer: one is live, the others are parked -------------------------

// A printer that was never renamed is called after its model ("My X2D", "My K2"), so two of them can be told apart.
static std::string printed_default_name(const std::string& name, const std::string& model)
{
    if (!name.empty() && name != "My printer" && name != "My Printer")
        return name;
    const PrintedModel* m = printed_model(model);
    if (m == nullptr)
        return "My Printer";
    std::string short_name = m->name;
    for (const char* brand : {"Bambu Lab ", "Creality "})
        if (short_name.rfind(brand, 0) == 0)
            short_name.erase(0, std::char_traits<char>::length(brand));
    return "My " + short_name;
}

// The name in a printer's own settings, "" when it was never renamed.
static std::string named_in(const json& store)
{
    const json settings = store.is_object() ? json::parse(text_of(store, "settings"), nullptr, false) : json();
    const std::string name = settings.is_object() ? text_of(settings, "name") : std::string();
    return name == "My printer" || name == "My Printer" ? std::string() : name;
}

// The same print kept twice (two computers saw it end, or one logged it late): shown once, as hubcore.js's onePerPrint
// does for the printer that is live (Ian, Dec 14). Two entries of one name whose times overlap on one printer, with the
// same job number where both have one, are one print.
static json one_per_print(json list)
{
    auto end_of   = [](const json& h) { return h.value("end", 0LL); };
    auto start_of = [&](const json& h) { return end_of(h) - static_cast<long long>(h.value("seconds", 0.0)); };
    if (!list.is_array())
        return json::array();
    list.erase(std::remove_if(list.begin(), list.end(), [](const json& h) { return !h.is_object(); }), list.end());
    std::stable_sort(list.begin(), list.end(), [&](const json& a, const json& b) { return end_of(a) < end_of(b); });
    json out = json::array();
    for (const json& h : list) {
        auto first = std::find_if(out.begin(), out.end(), [&](const json& o) {
            const std::string ta = text_of(o, "task"), tb = text_of(h, "task");
            return end_of(h) > 0 && text_of(o, "name") == text_of(h, "name") && (ta.empty() || tb.empty() || ta == tb) &&
                   start_of(o) <= end_of(h) && start_of(h) <= end_of(o);
        });
        if (first == out.end()) {
            out.push_back(h);
            continue;
        }
        auto blank = [](const json& o, const char* key) {
            const auto it = o.find(key);
            return it == o.end() || it->is_null() || (it->is_string() && it->get<std::string>().empty()) || (it->is_number() && it->get<double>() == 0);
        };
        for (const char* key : {"thumb", "plate", "grams", "layers"})
            if (blank(*first, key) && !blank(h, key))
                (*first)[key] = h[key];
    }
    return out;
}

// Home's Print History shows every printer on this computer (Ian, Dec 13): the prints of the printers that are not live,
// newest last as they are kept, each with its printer's name. No file or project: Open and Print Again belong to the
// printer that is live (sending one of these would go to the wrong printer).
static json others_history(const json& parked)
{
    json out = json::array();
    if (!parked.is_array())
        return out;
    for (const json& p : parked) {
        if (!p.is_object() || !p.contains("store"))
            continue;
        const json st = json::parse(text_of(p["store"], "stats"), nullptr, false);
        if (!st.is_object() || !st.contains("history") || !st["history"].is_array())
            continue;
        const std::string who = printed_default_name(named_in(p["store"]), text_of(p, "model"));
        for (json h : one_per_print(st["history"])) {
            if (!h.is_object())
                continue;
            h.erase("file");
            h.erase("project");
            h["printer"] = who;
            out.push_back(std::move(h));
        }
    }
    return out;
}

static void name_in(json& store, const std::string& name)
{
    json settings = json::parse(text_of(store, "settings"), nullptr, false);
    if (!settings.is_object())
        settings = json::object();
    settings["name"]  = name;
    store["settings"] = settings.dump();
}

// ---- the filament library, kept with the account ------------------------------------

static long long now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::string new_uid()
{
    std::random_device rd;
    static const char* hex = "0123456789abcdef";
    std::string        out;
    for (int i = 0; i < 32; ++i)
        out += hex[rd() & 15];
    return out;
}

// A spool as the account keeps it: everything but this computer's own number for it.
static json spool_of(const json& item)
{
    json out = item;
    out.erase("id");
    return out;
}

static std::string key_of(const json& item)
{
    const auto id = item.find("id");
    return id != item.end() && id->is_number() ? std::to_string(id->get<long long>()) : std::string();
}

json PrintedHub::library_stamp()
{
    json push = json::array();
    json lib  = json::parse(text_of(m_data["store"], "library"), nullptr, false);
    if (!lib.is_object() || !lib.contains("items") || !lib["items"].is_array())
        return push;
    if (!m_data.contains("libsync") || !m_data["libsync"].is_object())
        m_data["libsync"] = json::object();
    json& sync = m_data["libsync"];
    if (!sync.contains("ids") || !sync["ids"].is_object())
        sync["ids"] = json::object();
    json&                 ids = sync["ids"];
    std::set<std::string> here;
    const long long       now = now_ms();
    for (const json& item : lib["items"]) {
        const std::string key = key_of(item);
        if (key.empty())
            continue;
        here.insert(key);
        const std::string sig = spool_of(item).dump();
        if (!ids.contains(key))
            ids[key] = {{"uid", new_uid()}, {"at", now}, {"sig", sig}};
        else if (text_of(ids[key], "sig") != sig) {
            ids[key]["at"]  = now;
            ids[key]["sig"] = sig;
        } else
            continue;
        push.push_back({{"uid", ids[key]["uid"]}, {"item", spool_of(item)}, {"at", now}});
    }
    for (auto it = ids.begin(); it != ids.end();) {
        if (here.count(it.key()) == 0) {
            push.push_back({{"uid", text_of(it.value(), "uid")}, {"gone", true}, {"at", now}});
            it = ids.erase(it);
        } else
            ++it;
    }
    if (!push.empty())
        save();
    return push;
}

// What a printer's slots point at, moved from old spool numbers to new ones (a spool with no new
// number is let go: the printer's own reading shows there until it is matched again).
static void renumber_slots(json& store, const std::map<long long, long long>& moved)
{
    if (!store.is_object())
        return;
    json slots = json::parse(text_of(store, "slots"), nullptr, false);
    if (!slots.is_object() || !slots.contains("slots") || !slots["slots"].is_object())
        return;
    json kept = json::object();
    for (auto it = slots["slots"].begin(); it != slots["slots"].end(); ++it) {
        if (!it.value().is_number())
            continue;
        const auto to = moved.find(it.value().get<long long>());
        if (to != moved.end())
            kept[it.key()] = to->second;
    }
    slots["slots"]   = kept;
    slots["pending"] = nullptr; // a print in progress counts down nothing after the library changed under it
    store["slots"]   = slots.dump();
}

void PrintedHub::library_heard(const json& spools)
{
    if (!spools.is_array())
        return;
    const std::string email = PrintedAccount::get().email();
    if (email.empty())
        return;
    if (!m_data.contains("store") || !m_data["store"].is_object())
        m_data["store"] = json::object();
    json lib = json::parse(text_of(m_data["store"], "library"), nullptr, false);
    if (!lib.is_object())
        lib = json::object();
    if (!lib.contains("items") || !lib["items"].is_array())
        lib["items"] = json::array();
    if (!lib.contains("next") || !lib["next"].is_number())
        lib["next"] = 1;
    // A library emptied by signing out still remembers the account's spools: it joins again and takes them, never
    // reads as every spool deleted (a deleted spool is sent at once and forgotten here, so ids only outlive a wipe).
    const bool wiped = lib["items"].empty() && m_data.contains("libsync") && m_data["libsync"].is_object() &&
                       m_data["libsync"].contains("ids") && m_data["libsync"]["ids"].is_object() && !m_data["libsync"]["ids"].empty();
    // Another account on this computer: its spools are its own, every spool here starts over.
    if (wiped || !m_data.contains("libsync") || !m_data["libsync"].is_object() || text_of(m_data["libsync"], "account") != email)
        m_data["libsync"] = {{"account", email}, {"joined", false}, {"ids", json::object()}};
    library_stamp();
    json& sync = m_data["libsync"];
    json& ids  = sync["ids"];

    std::map<std::string, json> remote; // uid -> spool
    bool                        any_live = false;
    for (const json& sp : spools)
        if (sp.is_object() && !text_of(sp, "uid").empty() && sp.contains("at") && sp["at"].is_number()) {
            remote[text_of(sp, "uid")] = sp;
            any_live = any_live || !(sp.value("gone", false));
        }

    json push = json::array();
    if (!sync.value("joined", false)) {
        sync["joined"] = true;
        if (!any_live) {
            // The first computer on this account: its library becomes the account's.
            for (const json& item : lib["items"]) {
                const std::string key = key_of(item);
                if (!key.empty() && ids.contains(key))
                    push.push_back({{"uid", ids[key]["uid"]}, {"item", spool_of(item)}, {"at", ids[key]["at"]}});
            }
            save();
            PrintedAccount::get().library_push(push);
            return;
        }
        // The account already has a library: this computer takes it, and keeps its own aside.
        if (!m_data.contains("library_before_account"))
            m_data["library_before_account"] = text_of(m_data["store"], "library");
        std::map<long long, long long> moved;
        json                           items = json::array();
        json                           fresh = json::object();
        long long                      next  = 1;
        for (const auto& [uid, sp] : remote) {
            if (sp.value("gone", false) || !sp.contains("item") || !sp["item"].is_object())
                continue;
            json item  = sp["item"];
            item["id"] = next;
            // The same filament on both (name, material, colour): the printers' slots keep pointing at it.
            for (const json& old : lib["items"])
                if (key_of(old) != "" && text_of(old, "name") == text_of(item, "name") && text_of(old, "material") == text_of(item, "material") &&
                    text_of(old, "color") == text_of(item, "color") && moved.count(old["id"].get<long long>()) == 0) {
                    moved[old["id"].get<long long>()] = next;
                    break;
                }
            fresh[std::to_string(next)] = {{"uid", uid}, {"at", sp["at"]}, {"sig", spool_of(item).dump()}};
            items.push_back(std::move(item));
            ++next;
        }
        lib["items"] = items;
        lib["next"]  = next;
        ids          = fresh;
        m_data["store"]["library"] = lib.dump();
        renumber_slots(m_data["store"], moved);
        if (m_data.contains("parked") && m_data["parked"].is_array())
            for (json& other : m_data["parked"])
                if (other.contains("store"))
                    renumber_slots(other["store"], moved);
        save();
        // Told, not reloaded: a reload in the middle of setup's Connect lost the printer picked there.
        broadcast({{"type", "store"}, {"key", "library"}, {"value", m_data["store"]["library"]}});
        if (m_data["store"].contains("slots"))
            broadcast({{"type", "store"}, {"key", "slots"}, {"value", m_data["store"]["slots"]}});
        return;
    }

    // Joined: the newer change wins, spool by spool.
    std::map<std::string, std::string> key_by_uid;
    for (auto it = ids.begin(); it != ids.end(); ++it)
        key_by_uid[text_of(it.value(), "uid")] = it.key();
    bool      changed = false;
    long long next    = lib["next"].get<long long>();
    for (const auto& [uid, sp] : remote) {
        const auto      found = key_by_uid.find(uid);
        const long long at    = sp["at"].get<long long>();
        if (sp.value("gone", false)) {
            if (found == key_by_uid.end())
                continue;
            if (ids[found->second].value("at", 0LL) > at)
                continue; // changed here after it was deleted there: this computer sends it back below
            json kept = json::array();
            for (const json& item : lib["items"])
                if (key_of(item) != found->second)
                    kept.push_back(item);
            lib["items"] = kept;
            ids.erase(found->second);
            changed = true;
        } else if (!sp.contains("item") || !sp["item"].is_object()) {
            continue;
        } else if (found != key_by_uid.end()) {
            if (at <= ids[found->second].value("at", 0LL))
                continue;
            for (json& item : lib["items"])
                if (key_of(item) == found->second) {
                    const json id = item["id"];
                    item          = sp["item"];
                    item["id"]    = id;
                    ids[found->second] = {{"uid", uid}, {"at", at}, {"sig", spool_of(item).dump()}};
                    changed            = true;
                }
        } else {
            json item  = sp["item"];
            item["id"] = next;
            ids[std::to_string(next)] = {{"uid", uid}, {"at", at}, {"sig", spool_of(item).dump()}};
            lib["items"].push_back(std::move(item));
            ++next;
            changed = true;
        }
    }
    lib["next"] = next;
    // What this computer changed that the account has not got (it was offline, or changed it later).
    for (const json& item : lib["items"]) {
        const std::string key = key_of(item);
        if (key.empty() || !ids.contains(key))
            continue;
        const std::string uid = text_of(ids[key], "uid");
        const auto        r   = remote.find(uid);
        if (r == remote.end() || r->second["at"].get<long long>() < ids[key].value("at", 0LL))
            push.push_back({{"uid", uid}, {"item", spool_of(item)}, {"at", ids[key]["at"]}});
    }
    if (changed) {
        const std::string text = lib.dump();
        m_data["store"]["library"] = text;
        save();
        broadcast({{"type", "store"}, {"key", "library"}, {"value", text}});
    }
    PrintedAccount::get().library_push(push);
}

void PrintedHub::printer_names_heard()
{
    PrintedAccount&   account = PrintedAccount::get();
    bool              live = false, parked_named = false;
    const std::string serial = text_of(m_data, "serial");
    if (configured() && !serial.empty()) {
        if (!m_data.contains("store") || !m_data["store"].is_object())
            m_data["store"] = json::object();
        const std::string here = named_in(m_data["store"]), kept = account.printer_name_kept(serial);
        if (here.empty() && !kept.empty()) {
            name_in(m_data["store"], kept);
            live = true;
        } else if (!here.empty() && (kept.empty() || kept == here))
            account.printer_named(serial, here, text_of(m_data, "model")); // sends only what the account lacks (a name, or its model)
        else if (here.empty() && kept.empty())
            account.printer_named(serial, printer_name(), text_of(m_data, "model")); // the account carries every printer, named or not
    }
    if (m_data.contains("parked") && m_data["parked"].is_array())
        for (json& other : m_data["parked"]) {
            const std::string s = text_of(other, "serial");
            if (s.empty())
                continue;
            if (!other.contains("store") || !other["store"].is_object())
                other["store"] = json::object();
            const std::string here = named_in(other["store"]), kept = account.printer_name_kept(s);
            if (here.empty() && !kept.empty()) {
                name_in(other["store"], kept);
                other["name"] = kept;
                parked_named  = true;
            } else if (!here.empty() && (kept.empty() || kept == here))
                account.printer_named(s, here, text_of(other, "model"));
            else if (here.empty() && kept.empty())
                account.printer_named(s, printed_default_name(text_of(other, "name"), text_of(other, "model")), text_of(other, "model"));
        }
    if (live || parked_named)
        save();
    if (live)
        broadcast({{"type", "store"}, {"key", "settings"}, {"value", m_data["store"]["settings"]}});
    if (live || parked_named)
        broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
    adopt_found();
}

std::string PrintedHub::printer_name() const
{
    const auto store = m_data.find("store");
    const json settings = store != m_data.end() ? json::parse(text_of(*store, "settings"), nullptr, false) : json();
    const std::string name = settings.is_object() ? text_of(settings, "name") : std::string();
    return printed_default_name(name, text_of(m_data, "model"));
}

// Sets the live printer aside with everything that is its own, leaving no live printer.
void PrintedHub::park_live()
{
    m_others_view = nullptr;
    m_link->stop();
    m_k2->stop();
    m_started = false;
    PrintedCamera::get().configure("", "", "", nullptr);
    if (!m_moved_from.empty()) {
        m_data["host"] = m_moved_from; // the new address was never confirmed
        m_moved_from.clear();
    }
    m_fails     = 0;
    m_next_look = {};
    // Also one whose access code was lost: it keeps its name, hours and slots, and asks for the code when it is next used.
    m_code_unread = false;
    if (configured() || (!text_of(m_data, "host").empty() && !text_of(m_data, "model").empty())) {
        json other = json::object();
        other["id"]   = text_of(m_data, "id").empty() ? std::to_string(wxGetUTCTimeMillis().GetValue()) : text_of(m_data, "id");
        other["name"] = printer_name();
        for (const char* key : PRINTER_KEYS)
            if (m_data.contains(key))
                other[key] = m_data[key];
        other["store"] = json::object();
        for (const char* key : PRINTER_STORE)
            if (m_data["store"].contains(key))
                other["store"][key] = m_data["store"][key];
        m_data["parked"].push_back(std::move(other));
    }
    for (const char* key : PRINTER_KEYS)
        m_data.erase(key);
    m_data.erase("id");
    for (const char* key : PRINTER_STORE)
        m_data["store"].erase(key);
    m_state = "idle";
    m_error.clear();
}

// Makes a parked printer the live one. False when there is no such printer.
bool PrintedHub::make_live(const std::string& id)
{
    json& parked = m_data["parked"];
    for (size_t i = 0; i < parked.size(); ++i) {
        if (text_of(parked[i], "id") != id)
            continue;
        const json other = parked[i];
        parked.erase(i);
        // It was being followed in the background: it gets the real connection now.
        if (const auto o = m_others.find(id); o != m_others.end()) {
            if (o->second->link) o->second->link->stop();
            if (o->second->k2) o->second->k2->stop();
            m_others.erase(o);
        }
        park_live();
        for (const char* key : PRINTER_KEYS)
            if (other.contains(key))
                m_data[key] = other[key];
        m_data["id"] = id;
        if (other.contains("store") && other["store"].is_object())
            for (const char* key : PRINTER_STORE)
                if (other["store"].contains(key))
                    m_data["store"][key] = other["store"][key];
        // Its code now lives under the live printer's entry in the password store.
        printed_secret_forget(secret_name(id));
        m_parked_codes.erase(id);
        save();
        if (configured()) {
            m_state = "connecting";
            connect();
        }
        call_app("printed_easy", {{"set", "printer_model"}, {"value", text_of(m_data, "model")}});
        return true;
    }
    return false;
}

json* PrintedHub::parked(const std::string& id)
{
    for (json& other : m_data["parked"])
        if (text_of(other, "id") == id)
            return &other;
    return nullptr;
}

void PrintedHub::tell_other(const json& message)
{
    if (!m_views.empty() && m_others_view == m_views.front())
        WebView::RunScript(m_others_view, wxString::FromUTF8("window.P3DBridge&&window.P3DBridge.recv(" +
                                                             message.dump(-1, ' ', true, json::error_handler_t::replace) + ")"));
}

void PrintedHub::follow_others()
{
    if (m_views.empty())
        return;
    if (m_others_view != m_views.front()) { // another page answers now, or it started again: it has to hear everything anew
        m_others_view = m_views.front();
        for (auto& [id, o] : m_others)
            o->told = false;
    }
    // The ones that are gone, on screen now, or somewhere else.
    for (auto it = m_others.begin(); it != m_others.end();) {
        const json* p = parked(it->first);
        if (p == nullptr || text_of(*p, "host") != it->second->host) {
            tell_other({{"type", "other"}, {"id", it->first}, {"gone", true}});
            if (it->second->link) it->second->link->stop();
            if (it->second->k2) it->second->k2->stop();
            it = m_others.erase(it);
        } else
            ++it;
    }
    for (const json& p : m_data["parked"]) {
        const std::string   id = text_of(p, "id"), host = text_of(p, "host");
        const PrintedModel* model = printed_model(text_of(p, "model"));
        const bool          k2    = printed_is_creality(text_of(p, "model"));
        if (id.empty() || host.empty() || model == nullptr || (!k2 && text_of(p, "code").empty()))
            continue;
        std::shared_ptr<Other>& o = m_others[id];
        if (!o) {
            o       = std::make_shared<Other>();
            o->host = host;
            const std::weak_ptr<Other> weak = o;
            PrintedLink::Callbacks cb;
            cb.on_state = [this, id, weak](PrintedLink::State s, const std::string&) {
                on_gui([this, id, weak, name = std::string(state_name(s))] {
                    const auto me = weak.lock();
                    if (!me)
                        return;
                    me->state = name;
                    tell_other({{"type", "other"}, {"id", id}, {"state", name}});
                });
            };
            cb.on_report = [this, id, weak](const std::string& text) {
                on_gui([this, id, weak, text] {
                    if (weak.lock())
                        tell_other({{"type", "other"}, {"id", id}, {"text", text}});
                });
            };
            cb.on_serial = [](const std::string&) {};
            // The certificate this printer showed, when it was not known yet.
            cb.on_pin = [this, id](const std::string& pin) {
                on_gui([this, id, pin] {
                    if (json* other = parked(id); other != nullptr && text_of(*other, "pin").empty()) {
                        (*other)["pin"] = pin;
                        save();
                    }
                });
            };
            if (k2) {
                o->k2 = std::make_unique<PrintedK2Link>(cb);
                o->k2->start(host, model->usr_data, std::string(model->family) != "Ender-3V3");
            } else {
                o->link = std::make_unique<PrintedLink>(cb);
                o->link->start(host, text_of(p, "code"), text_of(p, "serial"), text_of(p, "pin"));
            }
        }
        if (!o->told) {
            o->told = true;
            tell_other({{"type", "other"}, {"id", id}, {"model", text_of(p, "model")}, {"store", p.contains("store") && p["store"].is_object() ? p["store"] : json::object()},
                        {"state", o->state.empty() ? std::string("connecting") : o->state}});
            if (o->link && o->state == "connected") // a full report, not only what changes next
                o->link->send("{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
        }
    }
}

void PrintedHub::ask_cards(PageAnswer done)
{
    follow_others();
    ask_page("GET", "/desk/cards", "", [this, done = std::move(done)](int status, const std::string& body) {
        const json all = status == 200 ? json::parse(body, nullptr, false) : json();
        if (all.is_object() && all.contains("cards") && all["cards"].is_array())
            m_cards_last = all["cards"];
        if (done)
            done(status, body);
    });
}

json PrintedHub::cards_for_phone()
{
    ask_cards({});
    return m_cards_last;
}

void PrintedHub::setup_picked(const std::string& printer_model, bool returning)
{
    m_setup_returning = returning;
    if (const PrintedModel* m = printed_model_named(printer_model); m != nullptr)
        m_setup_model = m->key;
    m_setup_pending = true;
    prepare_changed();
}

void PrintedHub::setup_done()
{
    m_setup_pending = false;
    prepare_changed();
}

void PrintedHub::prepare_changed()
{
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
}

void PrintedHub::keep_plan_printers()
{
    // Only once the plan is known: an app just opened, or offline, never loses a printer on a guess.
    if (!printed_paid_gate || !PrintedAccount::get().plan_known() || PrintedAccount::get().pro())
        return;
    if (!m_data.contains("parked") || !m_data["parked"].is_array())
        return;
    json&     parked = m_data["parked"];
    const int keep   = std::max(0, printed_printers_free - (configured() ? 1 : 0)); // the printer in use stays
    if (int(parked.size()) <= keep)
        return;
    const std::string acct = PrintedAccount::get().vault_key();
    while (int(parked.size()) > keep) {
        json&             other = parked[parked.size() - 1];
        const std::string id    = text_of(other, "id");
        if (!acct.empty()) {
            // Signed in on Free: put away with the account (code kept in the password store), back when Pro is.
            json away = other;
            away.erase("code");
            m_parked_codes.erase(id);
            m_data["vaults"][acct]["printers"].push_back(std::move(away));
            BOOST_LOG_TRIVIAL(info) << "printed: on Free, a saved printer was put away with the account (" << text_of(other, "model") << ")";
            parked.erase(parked.size() - 1);
            continue;
        }
        // Its name stays with the account (and in remember()), so it comes back by name if added again on Pro.
        remember(other, other.value("store", json::object()));
        printed_secret_forget(secret_name(id));
        m_parked_codes.erase(id);
        BOOST_LOG_TRIVIAL(info) << "printed: on Free, a saved printer was removed (" << text_of(other, "model") << ")";
        parked.erase(parked.size() - 1);
    }
    save();
}

bool PrintedHub::has_serial(const std::string& serial) const
{
    if (serial.empty())
        return false;
    if (text_of(m_data, "serial") == serial)
        return true;
    if (m_data.contains("parked") && m_data["parked"].is_array())
        for (const json& p : m_data["parked"])
            if (text_of(p, "serial") == serial)
                return true;
    return false;
}

// Called whenever the account or plan may have changed, and once at start.
void PrintedHub::account_state()
{
    PrintedAccount&   account = PrintedAccount::get();
    const std::string key     = account.signed_in() ? account.vault_key() : std::string();
    const std::string before  = text_of(m_data, "account_key");
    if (!account.signed_in() && !account.plan_known())
        return; // not started yet: nothing is known
    if (account.signed_in() && key.empty())
        return; // signed in, but which account is not known yet: never put printers away on a guess
    if (!before.empty() && before != key) {
        stash(before); // signed out, or another account signed in: the last account's printers go away with it
        m_data.erase("account_key");
        save();
    }
    if (!key.empty() && account.plan_known()) {
        if (before != key) {
            m_data["account_key"] = key;
            save();
        }
        unstash(key);
        // A printer kept with the account but never on this computer: listened for, and added once heard.
        look_for_printers();
        // A saved Creality kept without its serial, or with the old address-made one: asked once, so the account can
        // carry it by its own serial.
        auto unknown = [](const json& p) {
            const std::string serial = text_of(p, "serial");
            return printed_is_creality(text_of(p, "model")) && (serial.empty() || serial.rfind("creality-", 0) == 0);
        };
        bool unnamed = unknown(m_data);
        for (const json& other : m_data["parked"])
            unnamed = unnamed || unknown(other);
        if (unnamed && m_finder)
            m_finder->ask_creality();
    }
    keep_plan_printers();
}

void PrintedHub::stash(const std::string& key)
{
    const std::string live_id = text_of(m_data, "id");
    const bool        any     = configured() || !text_of(m_data, "host").empty() || !m_data["parked"].empty();
    if (any) {
        park_live(); // the live printer joins the others, its connection stopped
        save();      // every code is now in the password store under its printer
        json& vault = m_data["vaults"][key];
        if (!vault.contains("printers") || !vault["printers"].is_array())
            vault["printers"] = json::array();
        for (json other : m_data["parked"]) {
            other.erase("code");
            vault["printers"].push_back(std::move(other));
        }
        if (!live_id.empty())
            vault["live"] = live_id;
        m_data["parked"] = json::array();
        m_parked_codes.clear();
        for (auto& [id, o] : m_others) {
            if (o->link) o->link->stop();
            if (o->k2) o->k2->stop();
        }
        m_others.clear();
    }
    // The filament library is the account's: it comes back from the account at the next sign-in.
    m_data["store"].erase("library");
    m_data["store"].erase("library_before_account");
    m_data.erase("library_before_account");
    m_data.erase("libsync"); // the next sign-in joins afresh and takes the account's library
    BOOST_LOG_TRIVIAL(info) << "printed: signed out; " << (any ? "the printers were put away with the account" : "no printers") << ", this computer is clean";
    save();
    restart_pages();
}

void PrintedHub::unstash(const std::string& key)
{
    if (!m_data.contains("vaults") || !m_data["vaults"].is_object() || !m_data["vaults"].contains(key))
        return;
    json&       vault = m_data["vaults"][key];
    json        back  = json::array();
    int         count = (configured() ? 1 : 0) + int(m_data["parked"].size()), brought = 0;
    const int   limit = printer_limit();
    // The one in use when it was put away comes back first, so it is the one kept if the plan keeps only one.
    json list = vault.value("printers", json::array());
    const std::string was_live = text_of(vault, "live");
    std::stable_sort(list.begin(), list.end(), [&](const json& a, const json& b) { return text_of(a, "id") == was_live && text_of(b, "id") != was_live; });
    for (json other : list) {
        const std::string id = text_of(other, "id");
        if (!other.is_object() || id.empty())
            continue;
        if (has_serial(text_of(other, "serial"))) { // set up again here while signed out: that one stays
            printed_secret_forget(secret_name(id));
            continue;
        }
        if (count >= limit) {
            back.push_back(std::move(other));
            continue;
        }
        // Its code went to the password store under its id when it was put away (the flag is only ever on disk).
        std::string code;
        if (printed_secret_get(secret_name(id), code) && !code.empty()) {
            other["code"]       = code;
            m_parked_codes[id] = code;
        }
        m_data["parked"].push_back(std::move(other));
        ++count;
        ++brought;
    }
    const std::string live_id = text_of(vault, "live");
    if (back.empty())
        m_data["vaults"].erase(key);
    else
        vault["printers"] = back;
    if (brought == 0) {
        save();
        return;
    }
    BOOST_LOG_TRIVIAL(info) << "printed: signed in; " << brought << " printer(s) brought back from the account";
    if (PrintedAccount::get().printer_names_heard())
        printer_names_heard(); // names heard before they were back: give them now
    if (!configured()) {
        std::string first = text_of(m_data["parked"][0], "id");
        for (const json& p : m_data["parked"])
            if (text_of(p, "id") == live_id)
                first = live_id;
        make_live(first);
        restart_pages();
        return;
    }
    // The printer in use did not change (setup may be in the middle of finishing it): only the list is news.
    save();
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
}

void PrintedHub::adopt_found()
{
    PrintedAccount& account = PrintedAccount::get();
    if (!account.signed_in() || !account.plan_known() || !account.printer_names_heard())
        return;
    int       count = (configured() ? 1 : 0) + int(m_data["parked"].size());
    const int limit = printer_limit();
    const std::string acct = account.vault_key();
    std::vector<std::string> added;
    bool want_creality = false;
    for (const json& kept : account.printer_list()) {
        const std::string key = text_of(kept, "printer");
        if (key.empty() || count >= limit)
            continue;
        bool here = false;
        // Saved here already: by the key, or (a Creality) by its old address-made key.
        auto mine = [&](const json& p) {
            return PrintedAccount::printer_key(text_of(p, "serial")) == key ||
                   (printed_is_creality(text_of(p, "model")) && PrintedAccount::printer_key("creality-" + text_of(p, "host")) == key);
        };
        // A Creality heard by its own serial that the account still keeps under its old address-made one.
        auto heard_as = [&](const json& f) {
            return PrintedAccount::printer_key(text_of(f, "serial")) == key ||
                   (text_of(f, "maker") == "creality" && PrintedAccount::printer_key("creality-" + text_of(f, "host")) == key);
        };
        if (mine(m_data))
            here = true;
        for (const json& p : m_data["parked"])
            here = here || mine(p);
        if (m_data.contains("vaults") && m_data["vaults"].is_object() && m_data["vaults"].contains(acct))
            for (const json& p : m_data["vaults"][acct].value("printers", json::array()))
                here = here || mine(p);
        if (here)
            continue;
        const json* heard = nullptr;
        for (const json& f : m_found)
            if (heard_as(f))
                heard = &f;
        if (heard == nullptr) {
            want_creality = want_creality || printed_is_creality(text_of(kept, "model"));
            continue;
        }
        // Never twice: a printer heard with the serial of one saved here is that one, whatever key the account has.
        bool same = text_of(m_data, "serial") == text_of(*heard, "serial");
        for (const json& p : m_data["parked"])
            same = same || text_of(p, "serial") == text_of(*heard, "serial");
        if (same)
            continue;
        std::string model = printed_model_from_code(text_of(*heard, "model"));
        if (model.empty())
            model = text_of(kept, "model");
        if (printed_model(model) == nullptr || printed_is_creality(model) != (text_of(*heard, "maker") == "creality"))
            continue;
        json other = json::object();
        other["id"]     = std::to_string(wxGetUTCTimeMillis().GetValue() + long(added.size()));
        other["host"]   = text_of(*heard, "host");
        other["serial"] = text_of(*heard, "serial");
        other["model"]  = model;
        other["ams"]    = true;
        other["name"]   = text_of(kept, "name");
        other["store"]  = {{"settings", json({{"name", text_of(kept, "name")}}).dump()}};
        added.push_back(text_of(other, "id"));
        m_data["parked"].push_back(std::move(other));
        ++count;
        BOOST_LOG_TRIVIAL(info) << "printed: a printer kept with the account was found on this network (" << model << ")";
    }
    if (want_creality && m_finder)
        m_finder->ask_creality();
    if (added.empty())
        return;
    if (!configured()) {
        make_live(added.front());
        restart_pages();
        return;
    }
    save();
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
}

void PrintedHub::account_changed(const std::string& note)
{
    account_state();
    const json status = PrintedApi::get().ai_status();
    broadcast({{"type", "ai"}, {"ai", status}, {"error", ""}, {"changed", false}, {"account_note", note}});
    // The plan also sets how many printers may be kept: the pages read that with the printer's facts.
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
    call_app("printed_pro_state", {{"on", status["plan"].value("gate", false) && status["plan"].value("allowed", false)}});
}

json PrintedHub::saved_printers(bool with_host) const
{
    json out = json::array();
    if (configured())
        out.push_back({{"id", text_of(m_data, "id")}, {"name", printer_name()}, {"model", text_of(m_data, "model")}, {"live", true}});
    for (const json& other : others_json())
        out.push_back({{"id", text_of(other, "id")}, {"name", printed_default_name(text_of(other, "name"), text_of(other, "model"))},
                       {"model", text_of(other, "model")}, {"live", false}});
    // For the owner's paired phone, which then needs no address typed. Never an access code or a serial number.
    if (with_host) {
        std::size_t i = 0;
        if (configured())
            out[i++]["host"] = text_of(m_data, "host");
        for (const json& other : others_json())
            out[i++]["host"] = text_of(other, "host");
    }
    return out;
}

std::string PrintedHub::switch_printer(const std::string& id, bool force)
{
    if (id.empty() || id == text_of(m_data, "id"))
        return {};
    if (has_job())
        return "The Send To Printer window is open. Close it or let it finish first.";
    const bool waiting = m_sport_until != std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now() < m_sport_until;
    if (waiting && !force)
        return "The print just sent was asked to run in Sport speed, and that is set when its first layer starts. Changing printer "
               "now loses it and the print runs at standard speed. Wait until it is printing, or change anyway.";
    // A new printer half set up is dropped.
    if (!text_of(m_data, "host").empty() && text_of(m_data, "model").empty()) {
        for (const char* key : PRINTER_KEYS)
            m_data.erase(key);
        m_data.erase("id");
    }
    if (!make_live(id))
        return "That printer is not saved here.";
    m_sport_until = {};
    // Simple's chosen spool belonged to the other printer's slots.
    printed_easy_forget_spool();
    restart_pages();
    return {};
}

json PrintedHub::others_json() const
{
    json out = json::array();
    const auto parked = m_data.find("parked");
    if (parked == m_data.end() || !parked->is_array())
        return out;
    for (const json& other : *parked) {
        json row = {{"id", text_of(other, "id")}, {"name", printed_default_name(text_of(other, "name"), text_of(other, "model"))},
                    {"model", text_of(other, "model")}, {"host", text_of(other, "host")}};
        // Its hours and prints as they stood when it was last the live printer.
        const auto store = other.find("store");
        const json stats = store != other.end() && store->is_object() ? json::parse(text_of(*store, "stats"), nullptr, false) : json();
        if (stats.is_object()) {
            row["hours"]    = stats.contains("run") && stats["run"].is_number() ? std::round(stats["run"].get<double>() / 360.0) / 10.0 : 0.0;
            row["prints"]   = stats.contains("prints") && stats["prints"].is_number() ? stats["prints"].get<double>() : 0.0;
            row["since"]    = stats.contains("since") && stats["since"].is_number() ? stats["since"].get<double>() : 0.0;
            row["lifetime"] = stats.value("manual", false);
            row["grams"]    = stats.contains("grams") && stats["grams"].is_number() ? std::round(stats["grams"].get<double>()) : 0.0;
        }
        // A Bambu Lab printer brought back from the account but never given its code on this computer: it cannot be
        // followed until it is (Home says so instead of "Connecting").
        row["needs_code"] = !printed_is_creality(text_of(other, "model")) && text_of(other, "code").empty();
        // Which spool of the shared library sits in which of its slots: {"A1": 3, "Ext": 5}.
        const json mine = store != other.end() && store->is_object() ? json::parse(text_of(*store, "slots"), nullptr, false) : json();
        row["slots"] = mine.is_object() && mine.contains("slots") && mine["slots"].is_object() ? mine["slots"] : json::object();
        out.push_back(std::move(row));
    }
    return out;
}

// A forgotten printer's hours, prints and name are kept by its serial number, and given back
// if that same printer is ever added again.
void PrintedHub::remember(const json& printer, const json& store)
{
    const std::string serial = text_of(printer, "serial");
    if (serial.empty() || !store.is_object())
        return;
    json kept = json::object();
    for (const char* key : {"settings", "stats"})
        if (store.contains(key))
            kept[key] = store[key];
    if (!kept.empty())
        m_data["known"][serial] = std::move(kept);
}

bool PrintedHub::recall()
{
    const std::string serial = text_of(m_data, "serial");
    if (serial.empty() || !m_data.contains("known") || !m_data["known"].is_object() || !m_data["known"].contains(serial))
        return false;
    const json kept = m_data["known"][serial];
    m_data["known"].erase(serial);
    for (const char* key : {"settings", "stats"})
        if (kept.contains(key))
            m_data["store"][key] = kept[key];
    save();
    return true;
}

// Every page starts again from the saved data: the live printer has changed under them.
void PrintedHub::restart_pages()
{
    // A page may still be saving the old printer's numbers as it goes: those are not this printer's.
    m_no_saves_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    broadcast({{"type", "reload"}});
}

void PrintedHub::start_if_configured()
{
    if (!m_started && configured())
        connect();
}

json PrintedHub::link_json() const
{
    return {{"state", m_state}, {"error", m_error}, {"configured", configured()}};
}

json PrintedHub::info_json() const
{
    // The printer the slicer is set to: right after the first-run setup, the one just picked there.
    std::string prepare;
    if (wxGetApp().preset_bundle != nullptr) {
        const auto* pm = wxGetApp().preset_bundle->printers.get_edited_preset().config.option<ConfigOptionString>("printer_model");
        if (const PrintedModel* m = pm != nullptr ? printed_model_named(pm->value) : nullptr; m != nullptr)
            prepare = m->key;
    }
    // Setup has just picked one and the slicer is still being set to it.
    if (prepare.empty())
        prepare = m_setup_model;
    // The model the connected printer announced on the network, for a Bambu Lab connection the page has lost
    // track of: connecting another printer reloads the page, so setup finishes with the printer's own word
    // instead of asking which printer it is (Ian, 2026-12-13). Same rule as printed_finish.
    std::string announced;
    if (!text_of(m_data, "code").empty())
        for (const json& f : m_found)
            if (text_of(f, "host") == text_of(m_data, "host"))
                if (const std::string said = printed_model_from_code(text_of(f, "model")); !said.empty() && !printed_is_creality(said))
                    announced = said;
    return {{"prepare_model", prepare},
            {"announced_model", announced},
            {"setting_up", m_setup_pending},
            {"returning", m_setup_returning},
            {"id", text_of(m_data, "id")},
            {"model", text_of(m_data, "model")},
            {"ams", m_data.value("ams", true)},
            {"host", text_of(m_data, "host")},
            {"camera", PrintedApi::get().camera_url()},
            {"name", printer_name()},
            {"others", others_json()},
            {"printer_limit", printer_limit()},
            {"version", printed_version},
            {"configured", configured()}};
}

// How many printers the user's plan lets them keep (PrintedPolicy.hpp).
int PrintedHub::printer_limit() const
{
    if (!printed_paid_gate)
        return 1000;
    // The account's own answer: PrintedApi's copy is only refreshed when the AI status is asked, and a sign-in
    // that brought printers back with it stale gave Pro one printer (Dec 13).
    return PrintedAccount::get().pro() ? printed_printers_pro : printed_printers_free;
}

void PrintedHub::attach(wxWebView* view)
{
    // A change of dark or light reloads every other web view; these take it as they are (theme_changed).
    view->Bind(EVT_WEBVIEW_RECREATED, [](wxCommandEvent&) {});
    if (view != nullptr && std::find(m_views.begin(), m_views.end(), view) == m_views.end())
        m_views.push_back(view);
    if (m_views.size() == 1)
        keep_plan_printers(); // at start, for someone not signed in (a signed-in account is checked when it answers)
}

void PrintedHub::detach(wxWebView* view) { m_views.erase(std::remove(m_views.begin(), m_views.end(), view), m_views.end()); }

// ---- records kept with the account: print history, calibration dates, the project list ----

namespace {
// A print as the account keeps it: no picture (too big) and no file paths (they are this computer's).
json lean_print(const json& h)
{
    json out = json::object();
    for (const char* key : {"name", "end", "seconds", "result", "layers", "plate", "grams", "partial", "task"})
        if (h.contains(key))
            out[key] = h[key];
    return out;
}
std::string print_key(const json& h) { return std::to_string(h.value("end", 0LL)) + "|" + text_of(h, "name"); }
json history_in(const json& store)
{
    const json st = json::parse(text_of(store, "stats"), nullptr, false);
    return st.is_object() && st.contains("history") && st["history"].is_array() ? st["history"] : json::array();
}
json lean_history(const json& store)
{
    json out = json::array();
    for (const json& h : history_in(store))
        if (h.is_object())
            out.push_back(lean_print(h));
    return out;
}
json calruns_in(const json& store)
{
    const json c = json::parse(text_of(store, "calruns"), nullptr, false);
    return c.is_object() ? c : json::object();
}
} // namespace

void PrintedHub::records_send(const json& printer, const json& store)
{
    PrintedAccount& account = PrintedAccount::get();
    const std::string scope = PrintedAccount::printer_key(text_of(printer, "serial"));
    if (!account.signed_in() || scope.empty())
        return;
    const json        history = {{"log", lean_history(store)}};
    const json        cal     = {{"runs", calruns_in(store)}};
    const std::string h = history.dump(), c = cal.dump();
    if (!history["log"].empty() && m_record_sent[scope + "|history"] != h) {
        m_record_sent[scope + "|history"] = h;
        account.record_push(scope, "history", history);
    }
    if (!cal["runs"].empty() && m_record_sent[scope + "|calruns"] != c) {
        m_record_sent[scope + "|calruns"] = c;
        account.record_push(scope, "calruns", cal);
    }
}

void PrintedHub::projects_send(const json& here)
{
    PrintedAccount& account = PrintedAccount::get();
    if (!account.signed_in())
        return;
    const std::string me = wxGetHostName().utf8_string();
    // This computer's projects, then the other computers' as the account last had them.
    json list = json::array();
    for (const json& f : here) {
        if (list.size() >= 20)
            break;
        list.push_back({{"name", text_of(f, "project_name")}, {"time", text_of(f, "time")}, {"plates", text_of(f, "plates")}, {"computer", me}});
    }
    for (const json& f : m_data.value("account_projects", json::array()))
        if (text_of(f, "computer") != me && list.size() < 40)
            list.push_back(f);
    const json        data = {{"list", list}};
    const std::string d    = data.dump();
    if (m_record_sent["account|projects"] == d)
        return;
    m_record_sent["account|projects"] = d;
    m_data["account_projects"]        = list;
    save();
    account.record_push("account", "projects", data);
}

void PrintedHub::records_heard(const json& records)
{
    if (!records.is_array())
        return;
    std::map<std::string, json> by; // scope|kind -> data
    for (const json& r : records)
        if (r.is_object() && r.contains("data") && r["data"].is_object())
            by[text_of(r, "scope") + "|" + text_of(r, "kind")] = r["data"];
    bool live_changed = false;
    auto merge = [&](json& printer, json& store, bool live) {
        const std::string scope = PrintedAccount::printer_key(text_of(printer, "serial"));
        if (scope.empty())
            return;
        bool changed = false;
        if (const auto r = by.find(scope + "|history"); r != by.end() && r->second.contains("log") && r->second["log"].is_array()) {
            m_record_sent[scope + "|history"] = r->second.dump();
            json st = json::parse(text_of(store, "stats"), nullptr, false);
            if (!st.is_object())
                st = json::object();
            json mine = st.contains("history") && st["history"].is_array() ? st["history"] : json::array();
            std::set<std::string> have;
            for (const json& h : mine)
                have.insert(print_key(h));
            bool added = false;
            for (const json& h : r->second["log"])
                if (h.is_object() && h.value("end", 0LL) > 0 && have.insert(print_key(h)).second) {
                    mine.push_back(h);
                    added = true;
                }
            if (added) {
                std::stable_sort(mine.begin(), mine.end(), [](const json& a, const json& b) { return a.value("end", 0LL) < b.value("end", 0LL); });
                while (mine.size() > 40)
                    mine.erase(mine.begin());
                st["history"] = mine;
                store["stats"] = st.dump();
                changed        = true;
            }
        }
        if (const auto r = by.find(scope + "|calruns"); r != by.end() && r->second.contains("runs") && r->second["runs"].is_object()) {
            m_record_sent[scope + "|calruns"] = r->second.dump();
            json runs = calruns_in(store);
            bool later = false;
            for (auto it = r->second["runs"].begin(); it != r->second["runs"].end(); ++it)
                if (it.value().is_number() && (!runs.contains(it.key()) || !runs[it.key()].is_number() || runs[it.key()].get<double>() < it.value().get<double>())) {
                    runs[it.key()] = it.value();
                    later          = true;
                }
            if (later) {
                store["calruns"] = runs.dump();
                changed          = true;
            }
        }
        if (changed && live)
            live_changed = true;
        records_send(printer, store); // whatever this computer had that the account did not
    };
    if (!m_data.contains("store") || !m_data["store"].is_object())
        m_data["store"] = json::object();
    if (configured())
        merge(m_data, m_data["store"], true);
    for (json& other : m_data["parked"]) {
        if (!other.contains("store") || !other["store"].is_object())
            other["store"] = json::object();
        merge(other, other["store"], false);
    }
    if (const auto r = by.find("account|projects"); r != by.end() && r->second.contains("list") && r->second["list"].is_array()) {
        m_data["account_projects"]        = r->second["list"];
        m_record_sent["account|projects"] = r->second.dump();
    }
    save();
    if (live_changed) {
        broadcast({{"type", "store"}, {"key", "stats"}, {"value", m_data["store"]["stats"]}});
        if (m_data["store"].contains("calruns"))
            broadcast({{"type", "store"}, {"key", "calruns"}, {"value", m_data["store"]["calruns"]}});
    }
    send_recent();
}

void PrintedHub::send_recent()
{
    MainFrame* frame = wxGetApp().mainframe;
    if (frame == nullptr)
        return;
    boost::property_tree::wptree data;
    frame->get_recent_projects(data, INT_MAX);
    json list = json::array();
    for (const auto& kv : data) {
        json one = json::object();
        for (const wchar_t* key : {L"project_name", L"path", L"time", L"image", L"plates"}) {
            const std::wstring value = kv.second.get<std::wstring>(key, L"");
            if (!value.empty())
                one[into_u8(wxString(key))] = into_u8(wxString(value));
        }
        list.push_back(std::move(one));
    }
    projects_send(list);
    // The other computers' projects on this account: shown after this computer's, not openable here.
    const std::string me = wxGetHostName().utf8_string();
    for (const json& f : m_data.value("account_projects", json::array()))
        if (text_of(f, "computer") != me && !text_of(f, "name").empty())
            list.push_back({{"project_name", text_of(f, "name")}, {"time", text_of(f, "time")}, {"plates", text_of(f, "plates")}, {"other", text_of(f, "computer")}});
    broadcast({{"type", "recent"}, {"list", std::move(list)}, {"others", others_history(m_data["parked"])}});
}

void PrintedHub::broadcast(const json& message)
{
    if (m_views.empty())
        return;
    // ASCII-only JSON is also a valid JavaScript literal.
    const wxString js = wxString::FromUTF8("window.P3DBridge&&window.P3DBridge.recv(" +
                                           message.dump(-1, ' ', true, json::error_handler_t::replace) + ")");
    for (wxWebView* view : m_views)
        WebView::RunScript(view, js);
}

void PrintedHub::on_message(const std::string& text)
{
    const json msg = json::parse(text, nullptr, false);
    if (!msg.is_object())
        return;
    const std::string command = text_of(msg, "command");
    const json        data    = msg.contains("data") && msg["data"].is_object() ? msg["data"] : json::object();

    if (command == "printed_hello") {
        // A page has loaded: give it the saved data and the state of the connection, and ask
        // the printer for a full report so the page is not left waiting for the next change.
        start_if_configured();
        m_others_view = nullptr; // it may be the page that follows the others
        PrintedUpdate::get().hello();
        broadcast({{"type", "init"}, {"store", m_data["store"]}, {"info", info_json()}, {"link", link_json()}, {"prefs", m_data["prefs"]},
                   {"job", m_job}, {"update", PrintedUpdate::get().state()}});
        if (m_state == "connected")
            m_link->send("{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
    } else if (command == "printed_resync") {
        // Sync: ask the printer to say everything again (spools, state). Only a question.
        if (m_state == "connected")
            m_link->send("{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
    } else if (command == "printed_update") {
        PrintedUpdate::get().message(text_of(data, "do"));
    } else if (command == "printed_contact") {
        // Settings > About: a new email to PRINT3D's support address (fixed here, never from the page).
        wxLaunchDefaultBrowser("mailto:support@tryprint3d.com?subject=PRINT3D%20" + wxString::FromUTF8(printed_version));
    } else if (command == "printed_chat_open") {
        // Settings > Support > Start Chat.
        if (wxGetApp().mainframe != nullptr)
            printed_open_chat(wxGetApp().mainframe);
    } else if (command == "printed_chat") {
        // Chat With Us (chat.html): a message to Ian, or a question for his replies, passed to the relay. A guest's
        // conversation is found by this computer's own random chat key, made once and kept in the app's settings.
        const std::string op = text_of(data, "op");
        if (op != "send" && op != "poll")
            return;
        auto*       cfg   = wxGetApp().app_config;
        std::string guest = cfg->get("printed_chat_key");
        if (guest.size() != 64) {
            std::random_device rd;
            static const char* digits = "0123456789abcdef";
            guest.clear();
            for (int i = 0; i < 64; ++i)
                guest += digits[rd() % 16];
            cfg->set("printed_chat_key", guest);
        }
        json body = data.contains("body") && data["body"].is_object() ? data["body"] : json::object();
        body["guest"]  = guest;
        if (op == "send") {
            // What Ian sees beside the message: this app's version and computer are said here, not by the page.
            json ctx = body.contains("ctx") && body["ctx"].is_object() ? body["ctx"] : json::object();
            ctx["app"] = std::string("PRINT3D ") + printed_version;
#if defined(__APPLE__)
            ctx["os"] = "Mac";
#elif defined(_WIN32)
            ctx["os"] = "Windows";
#else
            ctx["os"] = "Linux";
#endif
            body["ctx"] = ctx;
        }
        const int seq  = data.contains("seq") && data["seq"].is_number_integer() ? data["seq"].get<int>() : 0;
        PrintedAccount::get().chat("/v1/chat/" + op, body, [this, op, seq](unsigned status, const json& answer) {
            broadcast({{"type", "chat"}, {"op", op}, {"seq", seq}, {"status", static_cast<int>(status)}, {"body", answer}});
        });
    } else if (command == "printed_maint_guide") {
        // Settings > Maintenance: the maker's own maintenance guide for this kind of printer. Only these addresses,
        // picked by a short key; nothing from the page is opened as it is.
        static const std::map<std::string, const char*> guides = {
            {"x2d", "https://wiki.bambulab.com/en/x2d/maintenance/periodic-maintenance"},
            {"h2", "https://wiki.bambulab.com/en/h2/maintenance/period-maintenance"},
            {"x1", "https://wiki.bambulab.com/en/x1/maintenance/basic-maintenance"},
            {"p1", "https://wiki.bambulab.com/en/p1/maintenance/p1p-maintenance"},
            {"a1", "https://wiki.bambulab.com/en/a1/maintenance/basic-maintenance"},
            {"a1mini", "https://wiki.bambulab.com/en/a1-mini/maintenance/period-maintenance"},
            {"k2", "https://wiki.creality.com/en/k2-flagship-series/k2/maintenance-tips"},
            {"k1", "https://wiki.creality.com/en/k1-flagship-series/k1c/maintenance-tips"},
            {"ender", "https://wiki.creality.com/en/ender-series/ender-3-v3-ke/maintenance"},
            {"cfs", "https://wiki.creality.com/en/cfs/maintenance-tips"}};
        const auto g = guides.find(text_of(data, "guide"));
        if (g != guides.end())
            wxLaunchDefaultBrowser(wxString::FromUTF8(g->second));
    } else if (command == "printed_find") {
        // A setup screen is showing: listen for printers announcing themselves for a while
        // longer (the screen asks again every few seconds while it is open), and say what
        // has been heard so far.
        look_for_printers();
        // A Creality has to be asked. Not again and again: once one is listed, the list is enough.
        if (text_of(data, "maker") == "creality" &&
            std::none_of(m_found.begin(), m_found.end(), [](const json& p) { return text_of(p, "maker") == "creality"; }))
            m_finder->ask_creality();
        broadcast({{"type", "found"}, {"printers", m_found}});
    } else if (command == "printed_connect") {
        const std::string host = trimmed(text_of(data, "host"));
        const std::string code = trimmed(text_of(data, "code"));
        const bool        k2   = printed_is_creality(text_of(data, "model"));
        // What the pages asked for, so a log shows the path taken (never the code itself).
        BOOST_LOG_TRIVIAL(info) << "printed: connect asked: model '" << text_of(data, "model") << "', " << (code.empty() ? "no code" : "with a code")
                                << "; saved printer '" << text_of(m_data, "model") << "', " << int(m_data["parked"].size()) << " set aside";
        if (host.empty() || (code.empty() && !k2))
            return;
        // Never over a saved printer: one at another address is a new printer, and the saved one is set aside
        // first (Ian, 2026-12-12: re-adding the X2D replaced the K2). The same printer at a new address
        // (its serial number, as heard on the network) is still just moved.
        if (configured() && text_of(m_data, "host") != host) {
            std::string theirs;
            for (const json& f : m_found)
                if (text_of(f, "host") == host)
                    theirs = text_of(f, "serial");
            if (theirs.empty() || theirs != text_of(m_data, "serial")) {
                BOOST_LOG_TRIVIAL(info) << "printed: connecting a new printer; the saved one is set aside first";
                park_live();
            }
        }
        if (text_of(m_data, "host") != host) {
            m_data.erase("serial");
            m_data.erase("pin");
            m_data.erase("cam_pin");
        }
        m_moved_from.clear();
        m_data["host"] = host;
        m_data["code"] = code;
        // A Creality never reports its serial over its connection: take the one it answered with on the network,
        // so the account can carry it to other computers (a Bambu Lab printer's comes in its own reports).
        if (text_of(m_data, "serial").empty())
            for (const json& f : m_found)
                if (text_of(f, "host") == host && !text_of(f, "serial").empty())
                    m_data["serial"] = text_of(f, "serial");
        m_code_unread  = false;
        if (k2)
            m_data["model"] = text_of(data, "model");
        else if (is_k2())
            m_data.erase("model");
        save();
        m_state = "connecting";
        m_error.clear();
        connect();
        broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}, {"reset", true}});
    } else if (command == "printed_finish") {
        BOOST_LOG_TRIVIAL(info) << "printed: setup finished with model '" << text_of(data, "model") << "'";
        m_setup_returning = false;
        if (data.contains("model") && data["model"].is_string()) {
            std::string model = data["model"].get<std::string>().substr(0, 24);
            // The printer's own word beats any screen's: the model it announced on the network. And a printer
            // connected with an access code is a Bambu Lab one, never a Creality (Ian, 2026-12-12: an X2D was
            // saved as a K2 twice).
            for (const json& f : m_found)
                if (text_of(f, "host") == text_of(m_data, "host"))
                    if (const std::string said = printed_model_from_code(text_of(f, "model")); !said.empty())
                        model = said;
            const bool bambu_link = !text_of(m_data, "code").empty();
            if (printed_model(model) == nullptr || printed_is_creality(model) == bambu_link) {
                BOOST_LOG_TRIVIAL(warning) << "printed: setup sent model '" << model << "' for a " << (bambu_link ? "Bambu Lab" : "Creality") << " connection; not saved";
                model.clear();
            }
            if (!model.empty())
                m_data["model"] = model;
        }
        if (data.contains("ams") && data["ams"].is_boolean())
            m_data["ams"] = data["ams"];
        if (text_of(m_data, "id").empty())
            m_data["id"] = std::to_string(wxGetUTCTimeMillis().GetValue());
        save();
        watch_camera();
        call_app("printed_easy", {{"set", "printer_model"}, {"value", text_of(m_data, "model")}});
        broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
    } else if (command == "printed_forget") {
        // Forgets the live printer, or a parked one when its id is given. With the live one
        // gone, the first parked printer takes its place.
        const std::string id = text_of(data, "id");
        BOOST_LOG_TRIVIAL(info) << "printed: forget asked for " << (id.empty() || id == text_of(m_data, "id") ? "the printer in use" : "a printer set aside");
        if (!id.empty() && id != text_of(m_data, "id")) {
            json& parked = m_data["parked"];
            for (size_t i = 0; i < parked.size(); ++i)
                if (text_of(parked[i], "id") == id) {
                    remember(parked[i], parked[i].value("store", json::object()));
                    PrintedAccount::get().printer_named(text_of(parked[i], "serial"), ""); // forgotten for good: not brought back at sign-in
                    printed_secret_forget(secret_name(id));
                    m_parked_codes.erase(id);
                    parked.erase(i);
                    break;
                }
            save();
            broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
            return;
        }
        m_link->stop();
        m_k2->stop();
        m_started = false;
        PrintedCamera::get().configure("", "", "", nullptr);
        m_moved_from.clear();
        m_code_unread = false;
        remember(m_data, m_data["store"]);
        PrintedAccount::get().printer_named(text_of(m_data, "serial"), ""); // forgotten for good: not brought back at sign-in
        for (const char* key : PRINTER_KEYS)
            m_data.erase(key);
        m_data.erase("id");
        for (const char* key : PRINTER_STORE)
            m_data["store"].erase(key);
        m_state = "idle";
        m_error.clear();
        if (!m_data["parked"].empty())
            make_live(text_of(m_data["parked"][0], "id"));
        else
            save();
        restart_pages();
    } else if (command == "printed_other_name" || command == "printed_other_totals") {
        // A saved printer that is not the live one: its name, or its hours and prints, typed by
        // the owner in Settings. Kept with it, and in force when it is next the live printer.
        const std::string id = text_of(data, "id");
        for (json& other : m_data["parked"]) {
            if (text_of(other, "id") != id)
                continue;
            if (!other.contains("store") || !other["store"].is_object())
                other["store"] = json::object();
            if (command == "printed_other_name") {
                const std::string name = trimmed(text_of(data, "name")).substr(0, 40);
                if (name.empty())
                    break;
                json settings = json::parse(text_of(other["store"], "settings"), nullptr, false);
                if (!settings.is_object())
                    settings = json::object();
                settings["name"]           = name;
                other["name"]              = name;
                other["store"]["settings"] = settings.dump();
                PrintedAccount::get().printer_named(text_of(other, "serial"), name, text_of(other, "model"));
            } else {
                const double hours  = data.contains("hours") && data["hours"].is_number() ? data["hours"].get<double>() : -1.0;
                const double prints = data.contains("prints") && data["prints"].is_number() ? data["prints"].get<double>() : -1.0;
                if (hours < 0 || hours > 200000 || prints < 0 || prints > 1000000)
                    break;
                json stats = json::parse(text_of(other["store"], "stats"), nullptr, false);
                if (!stats.is_object())
                    stats = json::object();
                stats["run"]            = hours * 3600.0;
                stats["prints"]         = std::round(prints);
                stats["manual"]         = true;
                other["store"]["stats"] = stats.dump();
            }
            save();
            broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
            break;
        }
    } else if (command == "printed_other_slot") {
        // The filament library put a spool into (or took it out of) a slot of a saved printer
        // that is not the live one: {id, slot, spool} with spool a library id or null.
        const std::string id = text_of(data, "id"), slot = text_of(data, "slot").substr(0, 4);
        for (json& other : m_data["parked"]) {
            if (text_of(other, "id") != id || slot.empty())
                continue;
            if (!other.contains("store") || !other["store"].is_object())
                other["store"] = json::object();
            json mine = json::parse(text_of(other["store"], "slots"), nullptr, false);
            if (!mine.is_object())
                mine = json::object();
            if (!mine.contains("slots") || !mine["slots"].is_object())
                mine["slots"] = json::object();
            if (data.contains("spool") && data["spool"].is_number_integer()) {
                // A spool sits in one slot only.
                for (auto it = mine["slots"].begin(); it != mine["slots"].end();)
                    it = *it == data["spool"] ? mine["slots"].erase(it) : std::next(it);
                mine["slots"][slot] = data["spool"];
            } else
                mine["slots"].erase(slot);
            // What that printer read in the slot under the last spool says nothing about this
            // one: the next report from it is the one to hold the new match to.
            if (mine.contains("snap") && mine["snap"].is_object())
                mine["snap"].erase(slot);
            other["store"]["slots"] = mine.dump();
            save();
            broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
            break;
        }
    } else if (command == "printed_add_printer") {
        BOOST_LOG_TRIVIAL(info) << "printed: add another printer asked; " << (configured() ? 1 : 0) + int(m_data["parked"].size()) << " saved, limit " << printer_limit();
        // The plan says how many printers may be kept (the pages dim Add and say why; this is
        // the lock behind them).
        if ((configured() ? 1 : 0) + int(m_data["parked"].size()) >= printer_limit())
            return;
        // Sets the live printer aside so the Printer page shows its connect screen for a new one.
        // One that only lacks its code is the one being connected.
        if (configured() || text_of(m_data, "host").empty()) {
            park_live();
            save();
            restart_pages();
        }
        call_app("printed_open_tab", {{"id", "printer"}});
    } else if (command == "printed_print_again") {
        // Print History's Print Again: the Send To Printer window for a print sent before.
        const std::string file = text_of(data, "file");
        wxGetApp().CallAfter([file] { printed_send_again(file); });
    } else if (command == "printed_switch") {
        // Makes another saved printer the live one. A new printer half set up is dropped.
        switch_printer(text_of(data, "id"), true);
    } else if (command == "printed_ai_copy" && PrintedApi::get().plan_allowed()) {
        // Any AI app that runs local tools (MCP) can use printed's connector: hand the user the
        // few lines such an app asks for, on the clipboard.
        const json setup = {{"mcpServers", {{"PRINT3D", {{"command", wxStandardPaths::Get().GetExecutablePath().utf8_string()},
                                                         {"args", json::array({"--printed-mcp"})}}}}}};
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(setup.dump(2))));
            wxTheClipboard->Close();
        }
    } else if (command == "printed_publish") {
        const std::string payload = text_of(data, "json");
        if (!payload.empty()) {
            if (is_k2())
                m_k2->send(payload);
            else
                m_link->send(payload);
        }
    } else if (command == "printed_sport") {
        // The printer goes back to its standard speed for every new print, and takes a speed only
        // once it is printing: wait for the first layer (an hour covers heating and levelling).
        m_print_state.clear();
        m_sport_until = std::chrono::steady_clock::now() + std::chrono::minutes(60);
    } else if (command == "printed_send_upload") {
        start_upload();
    } else if (command == "printed_send_cancel") {
        if (m_upload)
            m_upload->cancel();
        if (m_k2_upload || m_k2_again) {
            ++m_upload_run; // its progress callback cancels it
            m_k2_upload.reset();
            m_k2_again = false;
            broadcast({{"type", "send"}, {"state", "cancelled"}});
        }
    } else if (command == "printed_camera") {
        // A page showing Live View asks how the camera is doing; asking keeps it running.
        const PrintedCamera::Frame f = PrintedCamera::get().frame();
        broadcast({{"type", "camera"}, {"live", f.jpeg != nullptr}, {"note", f.note}});
    } else if (command == "printed_send_note") {
        m_last_send = {{"state", text_of(data, "state")}, {"text", text_of(data, "text")}};
    } else if (command == "printed_send_close") {
        if (m_job_closer) {
            // The window must not be destroyed from inside its own page's message.
            auto closer = m_job_closer;
            on_gui([closer] { closer(); });
        }
    } else if (command == "printed_api_reply") {
        const auto it = m_asked.find(data.value("id", -1));
        if (it != m_asked.end()) {
            const PageAnswer done = it->second;
            m_asked.erase(it);
            done(data.value("status", 500), text_of(data, "body"));
        }
    } else if (command == "printed_cards") {
        // Home: what every saved printer is doing, for its Printers card (followed in the background, never sent anything).
        ask_cards([this](int status, const std::string& body) {
            const json all = status == 200 ? json::parse(body, nullptr, false) : json();
            if (all.is_object() && all.contains("cards") && all["cards"].is_array())
                broadcast({{"type", "cards"}, {"cards", all["cards"]}});
        });
    } else if (command == "printed_recent") {
        send_recent();
    } else if (command == "printed_ai_status" || command == "printed_ai_connect" || command == "printed_ai_disconnect" || command == "printed_plan_start" || command == "printed_plan_stop") {
        std::string error;
        if (command == "printed_plan_start" || command == "printed_plan_stop")
            PrintedApi::get().start_plan(command == "printed_plan_start");
        if (command == "printed_ai_connect")
            error = PrintedApi::get().connect_claude();
        else if (command == "printed_ai_disconnect")
            error = PrintedApi::get().disconnect_claude();
        const json status = PrintedApi::get().ai_status();
        broadcast({{"type", "ai"}, {"ai", status}, {"error", error}, {"changed", command == "printed_ai_connect" || command == "printed_ai_disconnect"}});
        // The top bar's wordmark shows PRO while printed Pro is on.
        call_app("printed_pro_state", {{"on", status["plan"].value("gate", false) && status["plan"].value("allowed", false)}});
    } else if (command.rfind("printed_account_", 0) == 0) {
        // Settings > PRINT3D Pro: sign in by emailed code, start or manage the plan, sign out.
        PrintedAccount& account = PrintedAccount::get();
        const std::string what = command.substr(16);
        if (what == "code")
            account.ask_code(text_of(data, "email").substr(0, 254));
        else if (what == "signin")
            account.sign_in(text_of(data, "email").substr(0, 254), text_of(data, "code").substr(0, 12), text_of(data, "name").substr(0, 60),
                            data.contains("marketing") && data["marketing"].is_boolean() && data["marketing"].get<bool>());
        else if (what == "signout")
            account.sign_out();
        else if (what == "name")
            account.rename(text_of(data, "name").substr(0, 60));
        else if (what == "refresh")
            account.refresh();
        else if (what == "manage")
            account.manage();
        else if (what == "links")
            account.links();
        else if (what == "link")
            account.link_create(text_of(data, "name").substr(0, 40));
        else if (what == "unlink")
            account.link_revoke(text_of(data, "id").substr(0, 32));
        else if (what == "link_done")
            account.link_done();
        else if (what == "pair")
            account.pair();
        else if (what == "pair_done")
            account.pair_done();
        else if (what == "devices")
            account.devices();
        else if (what == "device_remove")
            account.device_remove(text_of(data, "id").substr(0, 12));
        else if (what == "device_rename")
            account.device_rename(text_of(data, "id").substr(0, 12), text_of(data, "name").substr(0, 40));
        else if (what == "delete")
            account.delete_account();
        else if (what == "link_copy") {
            // The new link's address goes on the clipboard from here: a page never holds it for long.
            if (!account.new_link_url().empty() && wxTheClipboard->Open()) {
                wxTheClipboard->SetData(new wxTextDataObject(wxString::FromUTF8(account.new_link_url())));
                wxTheClipboard->Close();
            }
        }
        else if (what == "checkout")
            // Billing not open on the relay: nothing is turned on; the page is drawn again.
            account.checkout([this] { account_changed(""); });
    } else if (command == "printed_save") {
        const std::string key = text_of(data, "key");
        if (!key.empty() && data.contains("value") && data["value"].is_string() && std::chrono::steady_clock::now() >= m_no_saves_until) {
            const std::string before = key == "settings" ? named_in(m_data["store"]) : std::string();
            m_data["store"][key] = data["value"];
            save();
            // A spool added, changed or deleted: the account's library hears of it.
            if (key == "library" && PrintedAccount::get().signed_in() && m_data.contains("libsync") && m_data["libsync"].value("joined", false))
                PrintedAccount::get().library_push(library_stamp());
            // A print finished or a calibration ran: the account keeps the history and dates too.
            if ((key == "stats" || key == "calruns") && configured())
                records_send(m_data, m_data["store"]);
            // Renamed: the account keeps the name too.
            if (key == "settings") {
                const std::string after = named_in(m_data["store"]);
                if (!after.empty() && after != before)
                    PrintedAccount::get().printer_named(text_of(m_data, "serial"), after, text_of(m_data, "model"));
            }
            // Every page keeps its own copy of the saved data; tell the others it changed.
            broadcast({{"type", "store"}, {"key", key}, {"value", data["value"]}});
        }
    } else if (command == "printed_other_save") {
        // What belongs to a printer that is not on screen: its hours and prints, its alerts, its slots.
        const std::string key = text_of(data, "key");
        json*             p   = parked(text_of(data, "id"));
        if (p != nullptr && data.contains("value") && data["value"].is_string() && std::chrono::steady_clock::now() >= m_no_saves_until &&
            std::find_if(std::begin(PRINTER_STORE), std::end(PRINTER_STORE), [&key](const char* k) { return key == k; }) != std::end(PRINTER_STORE)) {
            if (!p->contains("store") || !(*p)["store"].is_object())
                (*p)["store"] = json::object();
            (*p)["store"][key] = data["value"];
            save();
            if (key == "stats") {
                records_send(*p, (*p)["store"]); // a print finished on a printer followed in the background
                broadcast({{"type", "others"}, {"others", others_history(m_data["parked"])}});
            }
        }
    } else if (command == "printed_pref") {
        const std::string key = text_of(data, "key");
        if (!key.empty() && data.contains("value") && data["value"].is_boolean()) {
            m_data["prefs"][key] = data["value"];
            save();
            broadcast({{"type", "prefs"}, {"prefs", m_data["prefs"]}});
            call_app(command, data);
        }
    } else if (command == "printed_helper") {
        // The menu bar panel (PrintedHelper): its size, closing it, bringing PRINT3D forward.
        printed_helper_message(data);
    } else {
        call_app(command, data);
    }
}

void PrintedHub::plate_from_printer(const std::string& report)
{
    if (report.find("\"cur_id\"") == std::string::npos)
        return;
    const json msg = json::parse(report, nullptr, false);
    if (!msg.is_object() || !msg.contains("print") || !msg["print"].is_object())
        return;
    const json& print = msg["print"];
    if (!print.contains("device") || !print["device"].is_object() || !print["device"].contains("plate") || !print["device"]["plate"].is_object())
        return;
    const std::string id = print["device"]["plate"].value("cur_id", std::string());
    // The plate ids a printer has been seen to give, and the plate each is. An id not listed here is left alone:
    // the user picks the plate by hand, as on a printer that can't read its plate.
    // P0101: Textured PEI (Ian's X2D, 2026-12-12).
    static const std::map<std::string, std::string> plates{{"P0101", "Textured PEI"}};
    const auto it = plates.find(id);
    const std::string seen = text_of(m_data, "serial") + "|" + id;
    if (id.empty() || seen == m_plate_seen)
        return;
    Plater* p = wxGetApp().plater();
    if (it == plates.end() || p == nullptr || has_job() || p->is_background_process_slicing())
        return; // tried again at the next report
    m_plate_seen = seen;
    const std::string error = printed_set_build_plate(it->second);
    BOOST_LOG_TRIVIAL(info) << "printed: the printer reads plate " << id << ", Prepare set to " << it->second << (error.empty() ? "" : ": " + error);
}

void PrintedHub::sport_when_printing(const std::string& report)
{
    if (m_sport_until == std::chrono::steady_clock::time_point{})
        return;
    if (std::chrono::steady_clock::now() > m_sport_until) {
        m_sport_until = {};
        return;
    }
    if (report.find("\"layer_num\"") == std::string::npos && report.find("\"gcode_state\"") == std::string::npos)
        return;
    const json msg = json::parse(report, nullptr, false);
    if (!msg.is_object() || !msg.contains("print") || !msg["print"].is_object())
        return;
    const json&       print = msg["print"];
    const std::string state = print.value("gcode_state", std::string());
    if (!state.empty())
        m_print_state = state;
    if (state == "FAILED" || state == "FINISH") {
        m_sport_until = {};
        return;
    }
    // While the print is being got ready, some printers still report the last one's layer.
    if (m_print_state == "PREPARE" || m_print_state == "SLICING")
        return;
    if (print.contains("layer_num") && print["layer_num"].is_number_integer() && print["layer_num"].get<int>() >= 1) {
        m_sport_until = {};
        // 3 is Sport. Never 4 (Ludicrous).
        m_link->send("{\"print\":{\"sequence_id\":\"0\",\"command\":\"print_speed\",\"param\":\"3\"}}");
    }
}

void PrintedHub::call_app(const std::string& command, const json& data)
{
    if (!m_app_handler)
        return;
    try {
        m_app_handler(command, data);
    } catch (const std::exception& e) {
        // A page sent something of the wrong shape; nothing to do with it.
        BOOST_LOG_TRIVIAL(warning) << "printed: could not handle " << command << ": " << e.what();
    }
}

bool PrintedHub::pref(const std::string& key) const
{
    const auto it = m_data["prefs"].find(key);
    return it != m_data["prefs"].end() && it->is_boolean() && it->get<bool>();
}

std::string PrintedHub::printer_model() const { return text_of(m_data, "model"); }

bool PrintedHub::k2_live() const { return is_k2() && prepares_live(); }

bool PrintedHub::prepares_live() const
{
    if (!configured() || wxGetApp().preset_bundle == nullptr)
        return false;
    const auto* pm = wxGetApp().preset_bundle->printers.get_edited_preset().config.option<ConfigOptionString>("printer_model");
    return pm != nullptr && printed_model_named(pm->value) == printed_model(printer_model());
}

void PrintedHub::set_job(const json& job, const std::string& file)
{
    clear_job();
    m_job      = job;
    m_job_file = file;
    if (m_next_job_auto) {
        m_job["auto"] = true;
        if (m_next_job_picks.is_object() && !m_next_job_picks.empty())
            m_job["picks"] = m_next_job_picks;
    }
    m_next_job_auto  = false;
    m_next_job_picks = json();
    m_last_send     = {{"state", "waiting"}, {"text", "The Send To Printer window is open."}};
}

void PrintedHub::clear_job()
{
    // The window went away with nothing sent (Cancel, or its close button): say so, or the AI
    // would read "the window is open" for ever.
    if (m_last_send.is_object() && m_last_send.value("state", std::string()) == "waiting")
        m_last_send = {{"state", "cancelled"}, {"text", "The Send To Printer window was closed. Nothing was sent."}};
    if (m_upload)
        m_upload->cancel();
    m_upload.reset();
    ++m_upload_run;
    m_k2_upload.reset(); // left here, it would keep every later send from starting
    m_k2_again = false;
    m_job = json();
    m_job_file.clear();
}

// Copies the waiting file to the printer and tells the pages how it goes:
//   {type: "send", state: "uploading", sent, total} | "uploaded" | "failed" (error) | "cancelled"
// Starting the print is the page's next step (POST /api/print, answered by hubcore.js).
void PrintedHub::calibration_opened(const std::string& kind)
{
    m_cal_pending    = kind;
    m_cal_pending_at = std::chrono::steady_clock::now();
}

// A print is going to the printer in use: if it is a calibration test, that printer's "Last run" date for it is today
// (Ian, Dec 13: it was kept when Run was pressed on Home, sent or not). The plate says which test it is; the
// temperature tower does not say, so Home's last Run counts for it, within three hours.
void PrintedHub::calibration_sent()
{
    std::string kind;
    switch (wxGetApp().plater()->fff_print().calib_mode()) {
    case CalibMode::Calib_PA_Line:
    case CalibMode::Calib_PA_Pattern:
    case CalibMode::Calib_PA_Tower:
    case CalibMode::Calib_Auto_PA_Line: kind = "pressure_advance"; break;
    case CalibMode::Calib_Flow_Rate: kind = "flow_ratio"; break;
    case CalibMode::Calib_Temp_Tower: kind = "temperature"; break;
    case CalibMode::Calib_Vol_speed_Tower: kind = "max_volumetric"; break;
    case CalibMode::Calib_Retraction_tower: kind = "retraction"; break;
    default: break;
    }
    // The flow rate and temperature tests don't mark the plate: Home's last Run counts for a project that is a calibration
    // ("PRINT3D YOLO Flow Calibration"), sent within three hours of it.
    if (kind.empty() && !m_cal_pending.empty() && std::chrono::steady_clock::now() - m_cal_pending_at < std::chrono::hours(3)) {
        const std::string project = boost::algorithm::to_lower_copy(wxGetApp().plater()->get_project_name().utf8_string());
        if (project.find("calib") != std::string::npos || m_cal_pending == "temperature")
            kind = m_cal_pending;
    }
    m_cal_pending.clear();
    if (kind.empty())
        return;
    if (!m_data.contains("store") || !m_data["store"].is_object())
        m_data["store"] = json::object();
    json runs  = calruns_in(m_data["store"]);
    runs[kind] = static_cast<double>(std::time(nullptr));
    m_data["store"]["calruns"] = runs.dump();
    save();
    broadcast({{"type", "store"}, {"key", "calruns"}, {"value", m_data["store"]["calruns"]}});
    records_send(m_data, m_data["store"]);
    BOOST_LOG_TRIVIAL(info) << "printed: a calibration test was sent (" << kind << "); its date is kept for this printer";
}

void PrintedHub::start_upload()
{
    if (!m_job.is_object() || m_job_file.empty() || m_upload || m_k2_upload || m_k2_again)
        return;
    const std::string remote = text_of(m_job, "remote");
    if (!configured() || remote.empty()) {
        broadcast({{"type", "send"}, {"state", "failed"}, {"error", "No printer is set up."}});
        return;
    }
    calibration_sent();
    if (is_k2()) {
        start_k2_upload(text_of(m_data, "host"), remote, false);
        return;
    }
    const int run = ++m_upload_run;
    broadcast({{"type", "send"}, {"state", "uploading"}, {"sent", 0}, {"total", 0}});
    m_upload = PrintedUpload::start(
        text_of(m_data, "host"), text_of(m_data, "code"), text_of(m_data, "pin"), m_job_file, remote,
        [this, run](std::uint64_t sent, std::uint64_t total) {
            on_gui([this, run, sent, total] {
                if (run != m_upload_run)
                    return;
                if (total == 0) // it starts over
                    broadcast({{"type", "send"}, {"state", "again"}});
                else
                    broadcast({{"type", "send"}, {"state", "uploading"}, {"sent", sent}, {"total", total}});
            });
        },
        [this, run](bool ok, const std::string& error) {
            on_gui([this, run, ok, error] {
                if (run != m_upload_run)
                    return;
                m_upload.reset();
                if (ok)
                    broadcast({{"type", "send"}, {"state", "uploaded"}});
                else if (error.empty())
                    broadcast({{"type", "send"}, {"state", "cancelled"}});
                else
                    broadcast({{"type", "send"}, {"state", "failed"}, {"error", error}});
            });
        });
}

// A K2 takes the sliced G-code over plain HTTP, POST http://<printer>/upload/<name>, the way
// Creality Print sends it (CrealityPrint.cpp). Starting it is the page's next step, as for Bambu.
// A second try follows by itself when the connection drops, as it does for a Bambu (PrintedUpload).
void PrintedHub::start_k2_upload(const std::string& host, const std::string& remote, bool second)
{
    using Clock = std::chrono::steady_clock;
    // Only touched by the request's own thread.
    struct Seen
    {
        std::uint64_t     sent{0};
        int               percent{-1};
        bool              stalled{false};
        Clock::time_point at{Clock::now()};
    };
    const int run  = ++m_upload_run;
    auto      seen = std::make_shared<Seen>();
    broadcast({{"type", "send"}, {"state", "uploading"}, {"sent", 0}, {"total", 0}});
    m_k2_upload = Http::post("http://" + host + "/upload/" + Http::url_encode(remote))
        .form_add_file("file", fs::path(m_job_file), remote)
        .on_progress([this, run, seen, host, remote, second](Http::Progress p, bool& cancel) {
            cancel = seen->stalled || run != m_upload_run;
            if (cancel)
                return;
            const std::uint64_t sent = p.ulnow, total = p.ultotal;
            const auto          now  = Clock::now();
            if (sent != seen->sent) {
                seen->sent = sent;
                seen->at   = now;
            } else if (now - seen->at > std::chrono::seconds(total > 0 && sent >= total ? 120 : 30)) {
                // Nothing has moved for half a minute (or the printer has the file and says nothing): given up on.
                seen->stalled = cancel = true;
                on_gui([this, run, host, remote, second] { k2_upload_dropped(run, host, remote, second); });
                return;
            }
            // curl reports many times a second; the pages only need each percent.
            const int percent = total > 0 ? static_cast<int>(100 * sent / total) : 0;
            if (percent == seen->percent)
                return;
            seen->percent = percent;
            on_gui([this, run, sent, total] {
                if (run == m_upload_run)
                    broadcast({{"type", "send"}, {"state", "uploading"}, {"sent", sent}, {"total", total}});
            });
        })
        .on_complete([this, run](std::string, unsigned) {
            on_gui([this, run] {
                if (run != m_upload_run)
                    return;
                m_k2_upload.reset();
                broadcast({{"type", "send"}, {"state", "uploaded"}});
            });
        })
        .on_error([this, run, host, remote, second](std::string, std::string error, unsigned status) {
            on_gui([this, run, host, remote, second, error, status] {
                if (run != m_upload_run)
                    return;
                BOOST_LOG_TRIVIAL(warning) << "printed K2 upload: HTTP " << status << " " << error;
                if (status == 0) {
                    k2_upload_dropped(run, host, remote, second);
                    return;
                }
                m_k2_upload.reset();
                broadcast({{"type", "send"}, {"state", "failed"}, {"error", "The printer did not take the file. Its storage may be full. (HTTP " + std::to_string(status) + ")"}});
            });
        })
        .perform();
}

void PrintedHub::k2_upload_dropped(int run, const std::string& host, const std::string& remote, bool second)
{
    if (run != m_upload_run)
        return;
    m_k2_upload.reset();
    if (second) {
        broadcast({{"type", "send"}, {"state", "failed"}, {"error", printed_upload_dropped}});
        return;
    }
    // The old request stops counting here; the new one gets its own number. A moment's pause lets the printer notice.
    const int wait = ++m_upload_run;
    m_k2_again     = true;
    broadcast({{"type", "send"}, {"state", "again"}});
    std::thread([this, wait, host, remote] {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        on_gui([this, wait, host, remote] {
            if (wait != m_upload_run || !m_k2_again)
                return; // cancelled, or the window was closed
            m_k2_again = false;
            // The file is for the printer it was sent to, not for one switched to since.
            if (!is_k2() || text_of(m_data, "host") != host || m_job_file.empty())
                broadcast({{"type", "send"}, {"state", "failed"}, {"error", printed_upload_dropped}});
            else
                start_k2_upload(host, remote, true);
        });
    }).detach();
}

void PrintedHub::ask_page(const std::string& method, const std::string& path, const std::string& body, PageAnswer done)
{
    if (m_views.empty() || !done)
        return;
    // Requests no page ever answered must not pile up.
    while (m_asked.size() > 32)
        m_asked.erase(m_asked.begin());
    const int id = ++m_ask_id;
    m_asked[id]  = std::move(done);
    const json message = {{"type", "api"}, {"id", id}, {"method", method}, {"path", path}, {"body", body}};
    // One page is enough: every page holds the same state. The first is the oldest, a tab's page.
    WebView::RunScript(m_views.front(), wxString::FromUTF8("window.P3DBridge&&window.P3DBridge.recv(" +
                                                           message.dump(-1, ' ', true, json::error_handler_t::replace) + ")"));
}

void PrintedHub::look_for_printers()
{
    if (!m_finder) {
        m_finder = std::make_unique<PrintedFinder>([this](const PrintedFinder::Printer& p) {
            on_gui([this, p] {
                heard(p);
                // kept: the name the account keeps for this printer (a returning member sees it named).
                // A Creality the account still keeps under its old address-made serial is the same printer.
                std::string kept = PrintedAccount::get().printer_name_kept(p.serial);
                if (kept.empty() && p.creality)
                    kept = PrintedAccount::get().printer_name_kept("creality-" + p.host);
                const json entry = {{"host", p.host}, {"serial", p.serial}, {"model", p.model}, {"name", p.name}, {"lan_only", p.lan_only},
                                    {"maker", p.creality ? "creality" : "bambu"}, {"kept", kept}};
                for (auto& known : m_found) {
                    if (text_of(known, "serial") == p.serial) {
                        if (known == entry)
                            return; // nothing new
                        known = entry;
                        broadcast({{"type", "found"}, {"printers", m_found}});
                        return;
                    }
                }
                if (m_found.size() >= 16)
                    return;
                m_found.push_back(entry);
                broadcast({{"type", "found"}, {"printers", m_found}});
                // A saved Creality kept without its serial, or with the old address-made one: it is this one. It takes its real
                // serial; the account moves its name to it, and its history and calibration dates go to the account under it.
                bool named = false;
                const bool real = p.creality && p.serial.rfind("creality-", 0) != 0;
                auto fill = [&](json& sp) {
                    const std::string was = text_of(sp, "serial");
                    if (!p.creality || text_of(sp, "host") != p.host || !printed_is_creality(text_of(sp, "model")) ||
                        !(was.empty() || (real && was.rfind("creality-", 0) == 0)))
                        return;
                    sp["serial"] = p.serial;
                    named        = true;
                    if (!was.empty()) {
                        PrintedAccount& account = PrintedAccount::get();
                        std::string     name    = account.printer_name_kept(was);
                        if (name.empty() && sp.contains("store"))
                            name = named_in(sp["store"]);
                        if (!name.empty())
                            account.printer_named(p.serial, name, text_of(sp, "model"));
                        account.printer_named(was, "", ""); // the old key is let go
                        if (sp.contains("store") && sp["store"].is_object())
                            records_send(sp, sp["store"]);
                        BOOST_LOG_TRIVIAL(info) << "printed: a Creality now goes by its own serial (" << text_of(sp, "model") << ")";
                    }
                };
                fill(m_data);
                for (json& other : m_data["parked"])
                    fill(other);
                if (named) {
                    save();
                    if (PrintedAccount::get().printer_names_heard())
                        printer_names_heard(); // the account learns it
                }
                adopt_found(); // one of the account's printers, new to this computer?
            });
        });
    }
    m_finder->listen(20);
}

void PrintedHub::look_again()
{
    ++m_fails;
    if (!m_moved_from.empty()) {
        back_to_old_address();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!configured() || text_of(m_data, "serial").empty() || now < m_next_look)
        return;
    if (is_k2()) {
        // Asking goes to every address of the network, and mostly the printer is just switched off.
        if (m_fails < 3)
            return;
        m_next_look = now + std::chrono::minutes(10);
        look_for_printers();
        m_finder->ask_creality();
    } else {
        m_next_look = now + std::chrono::seconds(30);
        look_for_printers(); // only listens
    }
}

void PrintedHub::heard(const PrintedFinder::Printer& p)
{
    if (p.creality) {
        const std::string host = text_of(m_data, "host");
        if (m_fails < 3 || !is_k2() || m_state == "connected" || !m_moved_from.empty() || p.host == host || text_of(m_data, "serial").empty() ||
            !printed_model_has_code(printer_model(), p.model) || std::find(m_not_there.begin(), m_not_there.end(), p.host) != m_not_there.end())
            return;
        for (const json& other : others_json())
            if (text_of(other, "host") == p.host)
                return;
        m_moved_from   = host;
        m_unsure       = 0;
        m_data["host"] = p.host;
    } else {
        // A saved printer that is not in use: its new address is noted for when it is.
        if (m_data.contains("parked") && m_data["parked"].is_array())
            for (json& other : m_data["parked"])
                if (text_of(other, "serial") == p.serial && !text_of(other, "pin").empty() && text_of(other, "host") != p.host) {
                    other["host"] = p.host;
                    save();
                }
        // Without its certificate on record anybody could say this, and be sent the access code.
        if (is_k2() || m_state == "connected" || p.serial != text_of(m_data, "serial") || text_of(m_data, "pin").empty() ||
            p.host == text_of(m_data, "host") || !configured())
            return;
        m_data["host"] = p.host;
        save();
    }
    BOOST_LOG_TRIVIAL(info) << "printed: the printer has another address now";
    m_state = "connecting";
    m_error.clear();
    connect();
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
}

void PrintedHub::back_to_old_address()
{
    m_data["host"] = m_moved_from;
    m_moved_from.clear();
    save();
    m_state = "connecting";
    m_error.clear();
    connect();
    broadcast({{"type", "link"}, {"link", link_json()}, {"info", info_json()}});
}

void PrintedHub::action(const std::string& name) { broadcast({{"type", "action"}, {"name", name}}); }

void PrintedHub::theme_changed()
{
    // The pages change at once; a page that loads later is told before it is drawn (WebView.cpp).
    for (wxWebView* view : m_views) {
        if (wxWindow* page = view->GetParent(); dynamic_cast<PrintedWebPage*>(page) != nullptr)
            page->SetBackgroundColour(StateColor::darkModeColorFor(wxColour(5, 6, 7)));
        WebView::RunScript(view, wxString("window.P3DSetTheme&&window.P3DSetTheme('") + (printed_light_on ? "light" : "dark") + "')");
    }
}

PrintedWebPage::PrintedWebPage(wxWindow* parent, const std::string& page) : wxPanel(parent, wxID_ANY)
{
    SetBackgroundColour(StateColor::darkModeColorFor(wxColour(5, 6, 7)));
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    const wxString url = file_url_from_path(fs::path(resources_dir()) / "web" / "printed" / page) + (printed_light_on ? "?theme=light" : "");
    m_browser = WebView::CreateWebView(this, url);
    if (m_browser != nullptr) {
        m_browser->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED,
                        [](wxWebViewEvent& evt) { PrintedHub::get().on_message(evt.GetString().utf8_string()); });
        PrintedHub::get().attach(m_browser);
        sizer->Add(m_browser, 1, wxEXPAND);
    }
    SetSizer(sizer);
}

PrintedWebPage::~PrintedWebPage() { PrintedHub::get().detach(m_browser); }

} // namespace GUI
} // namespace Slic3r
