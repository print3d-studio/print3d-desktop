#include "PrintedAccount.hpp"

#include "GUI_App.hpp"
#include "PrintedApi.hpp"
#include "PrintedHub.hpp"
#include "PrintedPolicy.hpp"

#include "libslic3r/AppConfig.hpp"
#include "slic3r/Utils/Http.hpp"
#include "slic3r/Utils/PrintedCamera.hpp"
#include "slic3r/Utils/PrintedKeychain.hpp"

#include <boost/log/trivial.hpp>

#include <wx/app.h>
#include <wx/string.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <openssl/evp.h>
#include <memory>
#include <utility>

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace Slic3r {
namespace GUI {

using json = nlohmann::json;

namespace {

constexpr const char* KEY_NAME = "relay-device-key";  // in the system's password store
constexpr const char* KEPT     = "printed_account";   // the account as last heard, in the app's settings (never the key)
constexpr const char* NOTIFY   = "printed_notify";    // the print the phones are being told about (PrintedNotify)
constexpr const char* PRINTS   = "printed_link_prints"; // when each link last started a print: {link id: time}

std::string text(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string said(const json& body, const char* fallback)
{
    const std::string error = text(body, "error");
    return error.empty() ? std::string(fallback) : error;
}

// Only Stripe's own pages are ever opened, whatever the relay answered.
bool stripe_page(const std::string& url)
{
    return url.rfind("https://checkout.stripe.com/", 0) == 0 || url.rfind("https://billing.stripe.com/", 0) == 0;
}

} // namespace

PrintedAccount& PrintedAccount::get()
{
    static PrintedAccount account;
    return account;
}

void PrintedAccount::start()
{
    if (m_started)
        return;
    m_started = true;
    const json kept = json::parse(wxGetApp().app_config->get(KEPT), nullptr, false);
    if (kept.is_object())
        m_account = kept;
    m_signed_in = printed_secret_get(KEY_NAME, m_token) && !m_token.empty();
    if (m_signed_in)
        refresh();
    else {
        m_account = json::object();
        PrintedHub::get().account_state(); // signed out, and now known to be: an account's printers are put away
    }
    // An app left open for days must still hear that a plan was renewed, cancelled or ended,
    // and must drop Pro when its paid-to date passes: ask again every hour.
    m_hourly = std::make_shared<wxTimer>();
    m_hourly->Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        refresh();
        changed();
    });
    m_hourly->Start(60 * 60 * 1000);
    // Another computer, or the phone through it, may have changed a spool.
    m_library_timer = std::make_shared<wxTimer>();
    m_library_timer->Bind(wxEVT_TIMER, [this](wxTimerEvent&) { library_pull(); records_pull(); });
    m_library_timer->Start(2 * 60 * 1000);
    m_notify_kept = wxGetApp().app_config->get(NOTIFY);
    m_notify.restore(json::parse(m_notify_kept, nullptr, false));
    m_notify_timer = std::make_shared<wxTimer>();
    m_notify_timer->Bind(wxEVT_TIMER, [this](wxTimerEvent&) { tell_phones(); });
    m_notify_timer->Start(2000);
}

bool PrintedAccount::pro() const
{
    if (!m_signed_in)
        return false;
    const auto until = m_account.find("pro_until");
    return until != m_account.end() && until->is_number() && until->get<double>() > static_cast<double>(std::time(nullptr));
}

json PrintedAccount::shown() const
{
    json out = {{"signed_in", m_signed_in}, {"busy", m_busy}, {"waiting", m_watch > 0}, {"pro", pro()}};
    if (m_signed_in)
        for (const char* key : {"email", "name", "plan", "next_bill", "cancels", "trial_available"})
            if (m_account.contains(key))
                out[key] = m_account[key];
    // Connection links, each with when it last started a print (kept on this computer).
    const json prints = json::parse(wxGetApp().app_config->get(PRINTS), nullptr, false);
    json       links  = json::array();
    for (json link : m_links) {
        if (!link.is_object())
            continue;
        const std::string id = text(link, "id");
        if (prints.is_object() && prints.contains(id) && prints[id].is_number())
            link["printed"] = prints[id];
        links.push_back(std::move(link));
    }
    out["links"]     = std::move(links);
    out["links_max"] = m_links_max;
    // The line home: up | dialling | refused | replaced | off.
    out["line"] = m_line == PrintedRelay::State::Up ? "up" : m_line == PrintedRelay::State::Dialling ? "dialling" :
                  m_line == PrintedRelay::State::Refused ? "refused" : m_line == PrintedRelay::State::Replaced ? "replaced" : "off";
    if (!m_new_link_url.empty())
        out["new_link"] = {{"name", m_new_link_name}, {"url", m_new_link_url}};
    if (!m_pair_url.empty())
        out["pair"] = {{"url", m_pair_url}, {"expires", m_pair_expires}};
    out["devices"] = m_devices;
    return out;
}

// "line" is news about the line home or the links: the pages draw again and leave whatever
// they were saying on screen.
void PrintedAccount::changed(const std::string& note)
{
    hold_line();
    m_note = note;
    if (m_changed)
        m_changed();
}

void PrintedAccount::took(const json& account)
{
    if (!account.is_object())
        return;
    m_account    = account;
    m_plan_heard = true;
    wxGetApp().app_config->set(KEPT, m_account.dump(-1, ' ', false, json::error_handler_t::replace));
    wxGetApp().app_config->save(); // kept now, not only when the app closes
}

void PrintedAccount::forget()
{
    m_printer_names.clear();
    m_printer_list = json::array();
    m_names_heard  = false;
    printed_secret_forget(KEY_NAME);
    m_token.clear();
    m_signed_in  = false;
    m_plan_heard = false;
    m_watch      = 0;
    m_account   = json::object();
    m_links     = json::array();
    m_new_link_url.clear();
    m_new_link_name.clear();
    m_pair_url.clear();
    m_pair_expires = 0;
    m_devices = json::array();
    wxGetApp().app_config->set(KEPT, "");
}

// ---- the line home, and connection links ----

void PrintedAccount::hold_line()
{
    const bool want = m_signed_in && pro() && !m_token.empty();
    if (want && m_line_key != m_token) {
        m_line_key = m_token;
        PrintedRelay::Callbacks cb;
        cb.tools = [] { return PrintedApi::link_tools(); };
        cb.call  = [this](const std::string& tool, const std::string& args, const std::string& link_id, const std::string&) {
            const std::string result = PrintedApi::get().link_call(tool, args);
            // Which link started a print, and when, is shown beside that link.
            if (tool == "printed_print" && result.find("\"isError\":false") != std::string::npos && wxTheApp != nullptr)
                wxTheApp->CallAfter([this, link_id] { link_printed(link_id); });
            return result;
        };
        cb.ask = [](const std::string& what, const std::string& args, const std::string&) { return PrintedApi::get().phone_ask(what, args); };
        // Live video for the phone away from home: the printer's own H.264 frames go up the line
        // as they come, only while the relay says a phone is watching (and only with Pro).
        cb.video = [this](bool on) {
            if (on && PrintedApi::get().plan_allowed())
                PrintedCamera::get().set_video([this](std::string frame, bool key) { m_relay.send_video(std::move(frame), key); });
            else
                PrintedCamera::get().set_video(nullptr);
        };
        const std::string key = m_token;
        cb.on_state = [this, key](PrintedRelay::State state) {
            if (state != PrintedRelay::State::Up)
                PrintedCamera::get().set_video(nullptr);
            if (wxTheApp != nullptr)
                wxTheApp->CallAfter([this, state, key] { line_said(state, key); });
        };
        m_relay.start(printed_relay_url, m_token, std::move(cb));
    } else if (!want && !m_line_key.empty()) {
        m_line_key.clear();
        PrintedCamera::get().set_video(nullptr);
        m_relay.stop();
        m_line = PrintedRelay::State::Off;
    }
}

// GUI thread. `key` is the one that line was dialled with: news from a line since let go is dropped.
void PrintedAccount::line_said(PrintedRelay::State state, const std::string& key)
{
    if (key != m_line_key || state == m_line)
        return;
    const bool was_up = m_line == PrintedRelay::State::Up;
    m_line = state;
    if (state == PrintedRelay::State::Refused)
        refresh(); // the key may be dead: /v1/me says so, and signs this computer out
    if (state == PrintedRelay::State::Up) {
        m_notify.again();
        links();
    } else if (was_up || state != PrintedRelay::State::Dialling)
        changed("line");
}

// macOS slows an app down while its windows are covered (App Nap), and the phone's card would fall behind. Not while a
// print is followed. The Mac may still go to sleep by itself.
static void stay_quick(bool on)
{
#ifdef __APPLE__
    static id token = nullptr;
    if (on == (token != nullptr))
        return;
    const id info = reinterpret_cast<id (*)(Class, SEL)>(objc_msgSend)(objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
    if (on) {
        const id why = reinterpret_cast<id (*)(Class, SEL, const char*)>(objc_msgSend)(objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "Following a print");
        token = reinterpret_cast<id (*)(id, SEL, unsigned long long, id)>(objc_msgSend)(info, sel_registerName("beginActivityWithOptions:reason:"), 0x00EFFFFFULL, why);
        reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(token, sel_registerName("retain"));
    } else {
        reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend)(info, sel_registerName("endActivity:"), token);
        reinterpret_cast<void (*)(id, SEL)>(objc_msgSend)(token, sel_registerName("release"));
        token = nullptr;
    }
#else
    (void) on;
#endif
}

void PrintedAccount::tell_phones()
{
    if (m_line != PrintedRelay::State::Up || !pro() || !PrintedHub::get().has_printer())
        return; // (nothing is missed for good: the next look sees how the print stands)
    PrintedHub::get().ask_cards([this](int status, const std::string& body) {
        if (status != 200 || m_line != PrintedRelay::State::Up)
            return;
        const json all = json::parse(body, nullptr, false);
        if (!all.is_object() || !all.contains("cards"))
            return;
        for (const json& message : m_notify.step(all["cards"], static_cast<long long>(std::time(nullptr))))
            m_relay.send(message.dump(-1, ' ', false, json::error_handler_t::replace));
        stay_quick(m_notify.printing());
        const std::string kept = m_notify.kept().dump(-1, ' ', false, json::error_handler_t::replace);
        if (kept != m_notify_kept) {
            m_notify_kept = kept;
            wxGetApp().app_config->set(NOTIFY, kept);
        }
    });
}

void PrintedAccount::link_printed(const std::string& link_id)
{
    if (link_id.empty())
        return;
    json prints = json::parse(wxGetApp().app_config->get(PRINTS), nullptr, false);
    if (!prints.is_object())
        prints = json::object();
    prints[link_id] = static_cast<long long>(std::time(nullptr));
    wxGetApp().app_config->set(PRINTS, prints.dump());
    changed("line");
}

void PrintedAccount::links()
{
    if (!m_signed_in)
        return;
    call("GET", "/v1/links", json::object(), [this](unsigned status, const json& body) {
        if (status != 200 || !body.contains("links") || !body["links"].is_array())
            return;
        m_links     = body["links"];
        m_links_max = body.value("max", 5);
        changed("line");
    });
}

void PrintedAccount::link_create(const std::string& name)
{
    if (!m_signed_in || m_busy)
        return;
    m_busy = true;
    changed();
    call("POST", "/v1/links", {{"name", name}}, [this](unsigned status, const json& body) {
        m_busy = false;
        const std::string url = text(body, "url");
        // Only an address on PRINT3D's own relay is ever shown as a link.
        if (status == 200 && url.rfind(std::string(printed_relay_url) + "/c/", 0) == 0 && body.contains("link") && body["link"].is_object()) {
            m_new_link_url  = url;
            m_new_link_name = text(body["link"], "name");
            m_links.push_back(body["link"]);
            changed("link_made");
        } else {
            changed(status == 0 ? "PRINT3D could not reach its service. Check your internet and try again." : said(body, "The link could not be made. Try again."));
        }
    });
}

void PrintedAccount::link_revoke(const std::string& id)
{
    if (!m_signed_in || id.empty())
        return;
    call("POST", "/v1/links/revoke", {{"id", id}}, [this](unsigned status, const json& body) {
        if (status == 200 && body.contains("links") && body["links"].is_array()) {
            m_links = body["links"];
            m_new_link_url.clear();
            m_new_link_name.clear();
            changed();
        } else {
            changed(status == 0 ? "PRINT3D could not reach its service. The link is still on." : said(body, "The link could not be revoked. Try again."));
        }
    });
}

void PrintedAccount::pair()
{
    if (!m_signed_in)
        return;
    call("POST", "/v1/pair", json::object(), [this](unsigned status, const json& body) {
        if (status == 200 && body.contains("url") && body["url"].is_string()) {
            m_pair_url     = body["url"].get<std::string>();
            m_pair_expires = body.value("expires", 0LL);
            changed();
        } else
            changed(status == 0 ? "PRINT3D could not reach its service. Check the internet and try again." : said(body, "A code could not be made. Try again."));
    });
}

void PrintedAccount::pair_done()
{
    m_pair_url.clear();
    m_pair_expires = 0;
    changed();
}

void PrintedAccount::devices()
{
    if (!m_signed_in)
        return;
    call("GET", "/v1/devices", json::object(), [this](unsigned status, const json& body) {
        if (status == 200 && body.contains("devices") && body["devices"].is_array() && body["devices"] != m_devices) {
            m_devices = body["devices"];
            changed("line");
        }
    });
}

void PrintedAccount::device_remove(const std::string& id)
{
    if (!m_signed_in || id.empty())
        return;
    call("POST", "/v1/devices/remove", {{"id", id}}, [this](unsigned status, const json& body) {
        if (status == 200 && body.contains("devices") && body["devices"].is_array()) {
            m_devices = body["devices"];
            changed();
        } else
            changed(status == 0 ? "PRINT3D could not reach its service. It is still signed in." : said(body, "It could not be signed out. Try again."));
    });
}

void PrintedAccount::device_rename(const std::string& id, const std::string& name)
{
    if (!m_signed_in || id.empty() || name.empty())
        return;
    call("POST", "/v1/devices/rename", {{"id", id}, {"name", name}}, [this](unsigned status, const json& body) {
        if (status == 200 && body.contains("devices") && body["devices"].is_array()) {
            m_devices = body["devices"];
            changed();
        } else
            changed(status == 0 ? "PRINT3D could not reach its service. The name was not changed." : said(body, "The name could not be changed. Try again."));
    });
}

// ---- printer names ----

// What the relay knows a printer by: a hash of its serial, never the serial itself.
std::string PrintedAccount::printer_key(const std::string& serial)
{
    if (serial.empty())
        return {};
    const std::string in = "printed-printer:" + serial;
    unsigned char     md[EVP_MAX_MD_SIZE];
    unsigned int      n = 0;
    if (EVP_Digest(in.data(), in.size(), md, &n, EVP_sha256(), nullptr) != 1)
        return {};
    static const char* hex = "0123456789abcdef";
    std::string        out;
    for (unsigned int i = 0; i < n; ++i) {
        out += hex[md[i] >> 4];
        out += hex[md[i] & 15];
    }
    return out;
}

void PrintedAccount::printer_names()
{
    if (!m_signed_in)
        return;
    call("GET", "/v1/printers", json::object(), [this](unsigned status, const json& body) {
        if (status != 200 || !body.contains("printers") || !body["printers"].is_array())
            return; // offline: the names already given stay as they are
        m_printer_names.clear();
        m_printer_list = body["printers"];
        m_names_heard  = true;
        for (const json& p : body["printers"])
            if (p.is_object() && !text(p, "printer").empty() && !text(p, "name").empty())
                m_printer_names[text(p, "printer")] = text(p, "name");
        PrintedHub::get().printer_names_heard();
    });
}

void PrintedAccount::printer_named(const std::string& serial, const std::string& name, const std::string& model)
{
    const std::string key = printer_key(serial);
    if (!m_signed_in || key.empty())
        return;
    const auto had = m_printer_names.find(key);
    // Already kept as it is (a model the account lacks is still sent: names kept before models were).
    std::string kept_model;
    for (const json& p : m_printer_list)
        if (p.is_object() && text(p, "printer") == key)
            kept_model = text(p, "model");
    if (name.empty() ? had == m_printer_names.end() : (had != m_printer_names.end() && had->second == name && (model.empty() || model == kept_model)))
        return;
    for (json& p : m_printer_list)
        if (p.is_object() && text(p, "printer") == key && !model.empty())
            p["model"] = model;
    if (name.empty()) {
        m_printer_names.erase(key);
        // Gone from the account: from the list it gave too, so it is not looked for (or added) again here.
        m_printer_list.erase(std::remove_if(m_printer_list.begin(), m_printer_list.end(),
                                            [&key](const json& p) { return p.is_object() && text(p, "printer") == key; }),
                             m_printer_list.end());
    } else
        m_printer_names[key] = name;
    json body = {{"printer", key}, {"name", name}};
    if (!model.empty())
        body["model"] = model;
    call("POST", "/v1/printers/name", body, [](unsigned, const json&) {});
}

json PrintedAccount::printer_models() const
{
    json out = json::array();
    for (const json& p : m_printer_list)
        if (p.is_object() && !text(p, "model").empty() && std::find(out.begin(), out.end(), text(p, "model")) == out.end())
            out.push_back(text(p, "model"));
    return out;
}

std::string PrintedAccount::printer_name_kept(const std::string& serial) const
{
    const auto it = m_printer_names.find(printer_key(serial));
    return it != m_printer_names.end() ? it->second : std::string();
}

std::string PrintedAccount::vault_key() const
{
    std::string mail = email();
    std::transform(mail.begin(), mail.end(), mail.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return mail.empty() ? std::string() : printer_key("account:" + mail);
}

std::string PrintedAccount::email() const { return m_signed_in ? text(m_account, "email") : std::string(); }

void PrintedAccount::library_pull()
{
    if (!m_signed_in || text(m_account, "email").empty())
        return;
    call("GET", "/v1/library", json::object(), [](unsigned status, const json& body) {
        if (status == 200 && body.contains("spools") && body["spools"].is_array())
            PrintedHub::get().library_heard(body["spools"]);
    });
}

void PrintedAccount::records_pull()
{
    if (!m_signed_in || text(m_account, "email").empty())
        return;
    call("GET", "/v1/records", json::object(), [this](unsigned status, const json& body) {
        if (status != 200 || !body.contains("records") || !body["records"].is_array()) {
            BOOST_LOG_TRIVIAL(warning) << "printed records: the account's records could not be read (" << status << ")";
            return;
        }
        // What the account keeps, in a log line whenever it changes (sizes only: never names or files).
        std::string seen;
        for (const json& r : body["records"]) {
            if (!r.is_object() || !r.contains("data") || !r["data"].is_object())
                continue;
            const std::string kind = text(r, "kind"), scope = text(r, "scope").substr(0, 8);
            const json&       d    = r["data"];
            const size_t n = kind == "history" ? d.value("log", json::array()).size() :
                             kind == "calruns" ? d.value("runs", json::object()).size() :
                             kind == "projects" ? d.value("list", json::array()).size() : 0;
            seen += " " + kind + "@" + scope + "=" + std::to_string(n);
        }
        if (seen != m_records_seen) {
            m_records_seen = seen;
            BOOST_LOG_TRIVIAL(info) << "printed records: the account keeps" << (seen.empty() ? std::string(" nothing") : seen);
        }
        PrintedHub::get().records_heard(body["records"]);
    });
}

void PrintedAccount::record_push(const std::string& scope, const std::string& kind, const json& data)
{
    if (!m_signed_in || scope.empty())
        return;
    const long long at = static_cast<long long>(wxGetUTCTimeMillis().GetValue());
    call("POST", "/v1/records", {{"scope", scope}, {"kind", kind}, {"data", data}, {"at", at}}, [kind, scope](unsigned status, const json& body) {
        if (status != 200)
            BOOST_LOG_TRIVIAL(warning) << "printed records: the account did not take the " << kind << " (" << status << ")";
        else
            BOOST_LOG_TRIVIAL(info) << "printed records: sent " << kind << "@" << scope.substr(0, 8) << (body.is_object() && !body.value("kept", true) ? " (the account's was newer)" : "");
    });
}

// Forty spools a call: the relay takes a request of limited size.
void PrintedAccount::library_push(const json& spools)
{
    if (!m_signed_in || !spools.is_array() || spools.empty())
        return;
    for (size_t i = 0; i < spools.size(); i += 40) {
        json part = json::array();
        for (size_t j = i; j < std::min(spools.size(), i + 40); ++j)
            part.push_back(spools[j]);
        call("POST", "/v1/library", {{"spools", part}}, [](unsigned status, const json&) {
            if (status != 200)
                BOOST_LOG_TRIVIAL(warning) << "printed library: the account did not take a change (" << status << "), sent again on the next pull";
        });
    }
}

void PrintedAccount::delete_account()
{
    if (!m_signed_in)
        return;
    call("POST", "/v1/account/delete", {{"confirm", "DELETE"}}, [this](unsigned status, const json& body) {
        if (status == 200) {
            forget();
            changed("deleted");
        } else
            changed(status == 0 ? "PRINT3D could not reach its service. Nothing was deleted." : said(body, "The account could not be deleted. Try again."));
    });
}

void PrintedAccount::link_done()
{
    m_new_link_url.clear();
    m_new_link_name.clear();
    changed();
}

// One request to the relay. `done` runs on the GUI thread with the HTTP status (0 when the
// relay could not be reached) and the JSON it answered.
void PrintedAccount::call(const char* method, const std::string& path, const json& body, Done done)
{
    const std::string url  = std::string(printed_relay_url) + path;
    const bool        post = std::string(method) == "POST";
    Http              http = post ? Http::post(url) : Http::get(url);
    if (post)
        http.header("Content-Type", "application/json").set_post_body(body.dump(-1, ' ', false, json::error_handler_t::replace));
    if (!m_token.empty())
        http.header("Authorization", "Bearer " + m_token);
    const auto answer = [done](unsigned status, const std::string& text) {
        json parsed = json::parse(text, nullptr, false);
        if (!parsed.is_object())
            parsed = json::object();
        if (wxTheApp != nullptr)
            wxTheApp->CallAfter([done, status, parsed] { done(status, parsed); });
    };
    // The key and the sign-in code travel on this connection: the relay must prove it is the
    // relay. (The upstream Http class does not check certificates unless told to.)
    http.tls_verify(true);
#if defined(__APPLE__)
    http.ca_file("/etc/ssl/cert.pem"); // the Mac's own list of authorities; the app's OpenSSL has none
#endif
    http.timeout_connect(8)
        .timeout_max(20)
        .on_complete([answer](std::string text, unsigned status) { answer(status, text); })
        .on_error([answer](std::string text, std::string /*error*/, unsigned status) { answer(status, text); })
        .perform();
}

void PrintedAccount::chat(const std::string& path, const json& body, std::function<void(unsigned, const json&)> done)
{
    if (path != "/v1/chat/send" && path != "/v1/chat/poll")
        return;
    call("POST", path, body, [done](unsigned status, const json& answer) { done(status, answer); });
}

void PrintedAccount::ask_code(const std::string& email)
{
    if (m_busy)
        return;
    m_busy = true;
    changed();
    call("POST", "/v1/auth/start", {{"email", email}}, [this](unsigned status, const json& body) {
        m_busy = false;
        if (status == 200)
            changed("code_sent");
        else
            changed(status == 0 ? "PRINT3D could not reach its sign-in service. Check your internet and try again." : said(body, "That did not work. Try again."));
    });
}

void PrintedAccount::sign_in(const std::string& email, const std::string& code, const std::string& name, bool marketing)
{
    if (m_busy)
        return;
    m_busy = true;
    changed();
    json ask = {{"email", email}, {"code", code}, {"device", wxGetHostName().utf8_string()}};
    if (!name.empty())
        ask["name"] = name;
    if (marketing)
        ask["marketing"] = true;
    call("POST", "/v1/auth/verify", ask,
         [this](unsigned status, const json& body) {
             m_busy = false;
             const std::string token = text(body, "token");
             if (status != 200 || token.size() != 64) {
                 changed(status == 0 ? "PRINT3D could not reach its sign-in service. Check your internet and try again." : said(body, "That code is not right or has run out."));
                 return;
             }
             if (!printed_secret_set(KEY_NAME, token)) {
                 changed("This computer's password store would not keep the sign-in. Nothing was saved.");
                 return;
             }
             m_token     = token;
             m_signed_in = true;
             took(body.value("account", json::object()));
             ++m_sign_ins;
             m_names_heard = false; // this account's printers, not the ones heard before signing in
             changed("signed_in");
             printer_names();
             library_pull();
             records_pull();
         });
}

void PrintedAccount::sign_out()
{
    if (!m_signed_in)
        return;
    // Told to the relay so the key dies there too; forgotten here either way.
    call("POST", "/v1/signout", json::object(), [](unsigned, const json&) {});
    forget();
    changed();
}

void PrintedAccount::rename(const std::string& name)
{
    if (!m_signed_in)
        return;
    call("POST", "/v1/me", {{"name", name}}, [this](unsigned status, const json& body) {
        if (status == 200)
            took(body.value("account", json::object()));
        changed(status == 200 ? std::string() : said(body, "The name could not be saved."));
    });
}

void PrintedAccount::refresh()
{
    if (!m_signed_in)
        return;
    call("GET", "/v1/me", json::object(), [this](unsigned status, const json& body) {
        if (status == 401) {
            // Signed out from somewhere else, or the key was revoked.
            forget();
            changed();
            return;
        }
        if (status != 200)
            return; // offline: what was last heard stands
        const bool before = pro();
        took(body.value("account", json::object()));
        if (m_watch > 0 && pro() && !before)
            m_watch = 0;
        changed();
        if (pro())
            links();
        printer_names();
        library_pull();
        records_pull();
    });
}

// Stripe's page is in the browser now; the plan turns on a few seconds after it is finished.
// Ask every four seconds for up to ten minutes.
void PrintedAccount::watch_for_plan()
{
    m_watch = 150;
    if (!m_timer) {
        m_timer = std::make_shared<wxTimer>();
        m_timer->Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
            if (m_watch <= 0) {
                m_timer->Stop();
                changed();
                return;
            }
            --m_watch;
            refresh();
        });
    }
    if (!m_timer->IsRunning())
        m_timer->Start(4000);
}

void PrintedAccount::checkout(std::function<void()> not_open)
{
    if (!m_signed_in || m_busy)
        return;
    m_busy = true;
    changed();
    call("POST", "/v1/billing/checkout", json::object(), [this, not_open](unsigned status, const json& body) {
        m_busy = false;
        const std::string url = text(body, "url");
        if (status == 200 && stripe_page(url)) {
            wxLaunchDefaultBrowser(wxString::FromUTF8(url));
            watch_for_plan();
            changed("Finish in your browser. PRINT3D Pro turns on here by itself.");
        } else if (status == 503) {
            changed();
            if (not_open)
                not_open();
        } else if (status == 409) {
            refresh();
        } else {
            changed(status == 0 ? "PRINT3D could not reach its service. Check your internet and try again." : said(body, "That did not work. Try again."));
        }
    });
}

void PrintedAccount::manage()
{
    if (!m_signed_in || m_busy)
        return;
    m_busy = true;
    changed();
    call("POST", "/v1/billing/portal", json::object(), [this](unsigned status, const json& body) {
        m_busy = false;
        const std::string url = text(body, "url");
        if (status == 200 && stripe_page(url)) {
            wxLaunchDefaultBrowser(wxString::FromUTF8(url));
            watch_for_plan(); // a cancel or a new card shows up here the same way
            changed();
        } else {
            changed(status == 0 ? "PRINT3D could not reach its service. Check your internet and try again." : said(body, "That did not work. Try again."));
        }
    });
}

} // namespace GUI
} // namespace Slic3r
