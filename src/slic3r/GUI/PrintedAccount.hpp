#pragma once

#include "slic3r/Utils/PrintedNotify.hpp"
#include "slic3r/Utils/PrintedRelay.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>

class wxTimer;

namespace Slic3r {
namespace GUI {

// The user's PRINT3D account, kept by PRINT3D's relay (PrintedPolicy.hpp: printed_relay_url).
// There is none until someone goes to get PRINT3D Pro. Sign-in is an emailed code traded for
// a key that lives in the system's password store; PRINT3D Pro is a Stripe subscription whose
// pages open in the user's browser. Everything here runs on the GUI thread; answers from the
// relay come back to it.
class PrintedAccount
{
public:
    static PrintedAccount& get();

    // Called with each change: what to show ({signed_in, email, name, pro, plan, next_bill,
    // cancels, trial_available, busy, waiting}) and a line to say, if any.
    using Changed = std::function<void()>;
    void on_change(Changed fn) { m_changed = std::move(fn); }

    // Reads what was kept from the last run and asks the relay how things stand.
    void start();

    nlohmann::json shown() const;
    const std::string& note() const { return m_note; }   // an error or a hint for the page, cleared by the next action
    bool signed_in() const { return m_signed_in; }
    // True while the relay says PRINT3D Pro is on (as last heard: it also holds offline until
    // the paid date the relay gave).
    bool pro() const;
    // The plan is known: nobody is signed in, or the account has been heard from (kept from the last answer).
    // Not the copy kept on disk: a restart right after signing in can still hold the account before it (Dec 12).
    // Only after start() has read the sign-in from the password store: before that everyone looks signed out
    // (Dec 12: a printer was removed in the first second of start-up, twice).
    bool plan_known() const { return m_started && (!m_signed_in || m_plan_heard); }

    void ask_code(const std::string& email);                        // emails a sign-in code
    // name and marketing come from setup's Create Your Account (a sign-in from Settings sends neither).
    void sign_in(const std::string& email, const std::string& code, const std::string& name = {}, bool marketing = false);
    void sign_out();
    void rename(const std::string& name);
    void refresh();
    // Opens Stripe's page in the browser: to start PRINT3D Pro, or to manage or cancel it.
    // `not_open` is called instead when the relay has no billing yet.
    void checkout(std::function<void()> not_open);
    void manage();

    // Connection links: a private address an AI app on someone else's servers (ChatGPT, Grok)
    // uses to reach this app through the relay. Part of PRINT3D Pro. The address is shown
    // once, right after it is made (`new_link` in shown()), until link_done().
    void links();                               // asks the relay for the list
    void link_create(const std::string& name);
    void link_revoke(const std::string& id);
    void link_done();
    const std::string& new_link_url() const { return m_new_link_url; }

    // The PRINT3D phone app. pair() asks the relay for a QR code (one use, five minutes) that
    // the phone scans to sign in to this account (`pair` in shown(), until pair_done()).
    // devices() lists the account's computers and phones; device_remove() signs one out.
    void pair();
    void pair_done();
    void devices();
    void device_remove(const std::string& id);
    // device_rename() names a device for the owner (every phone pairs as "iPhone").
    void device_rename(const std::string& id, const std::string& name);
    // Deletes the account at the relay (a live plan is cancelled at once, no refund) and signs
    // this computer out.
    void delete_account();
    // Printer names, kept with the account so a printer added again (after a repair, or on another
    // computer) comes back with its name. The relay knows each printer only by a hash of its serial.
    void        printer_names();                                                   // asks the relay; PrintedHub::printer_names_heard() applies them
    void        printer_named(const std::string& serial, const std::string& name, const std::string& model = {}); // empty name forgets it
    // The models of the printers the account knows ("x2d"), once the names have been heard: setup
    // sets a returning member's new computer up for them.
    nlohmann::json printer_models() const;
    // Codes taken so far this run: setup tells a sign-in that worked by this going up (the note
    // after it is soon another, such as "line", and a key from an earlier install is already signed in).
    int            sign_ins() const { return m_sign_ins; }
    bool           printer_names_heard() const { return m_names_heard; }
    std::string printer_name_kept(const std::string& serial) const;                // "" when the account has none
    // The filament library, kept with the account spool by spool (PrintedHub::library_heard applies
    // what comes down; PrintedHub sends each change up with library_push).
    void        library_pull();
    void        library_push(const nlohmann::json& spools);
    // Records kept with the account (PrintedHub::records_heard merges them): each printer's print history and
    // calibration dates (scope: the printer's key), and the project list (scope "account").
    void        records_pull();
    void        record_push(const std::string& scope, const std::string& kind, const nlohmann::json& data);
    std::string email() const;
    // The account's printers as the relay lists them ({printer, name, model}), and the key each is kept under.
    const nlohmann::json& printer_list() const { return m_printer_list; }
    static std::string    printer_key(const std::string& serial);
    // What this computer files the signed-in account's put-away printers under: a hash of its email, "" when signed out.
    std::string vault_key() const;
    // Chat With Us: one POST to the relay's /v1/chat/... with this computer's key when signed in (the conversation is
    // the account's), else as a guest (the body carries the app's own chat key). `done` runs on the GUI thread.
    void chat(const std::string& path, const nlohmann::json& body, std::function<void(unsigned status, const nlohmann::json& body)> done);

private:
    PrintedAccount() = default;
    using Done = std::function<void(unsigned status, const nlohmann::json& body)>;
    void call(const char* method, const std::string& path, const nlohmann::json& body, Done done);
    void took(const nlohmann::json& account);
    void forget();
    void changed(const std::string& note = {});
    void watch_for_plan();
    // Holds the line to the relay open while signed in with PRINT3D Pro, and lets go of it otherwise.
    void hold_line();
    void line_said(PrintedRelay::State state, const std::string& key);
    void link_printed(const std::string& link_id);
    // Every few seconds while the line is up: what the printer is doing, for the phone's lock screen
    // card and notifications (PrintedNotify decides what is worth sending).
    void tell_phones();

    Changed        m_changed;
    std::string    m_token;
    nlohmann::json m_account = nlohmann::json::object();
    std::string    m_note;
    bool           m_signed_in{false};
    bool           m_busy{false};
    int            m_watch{0}; // refreshes left while a checkout is open in the browser
    std::shared_ptr<wxTimer> m_timer;
    std::shared_ptr<wxTimer> m_hourly; // asks the relay again while the app stays open
    bool           m_started{false};

    PrintedNotifyAll         m_notify;
    std::string              m_notify_kept;
    std::shared_ptr<wxTimer> m_notify_timer;

    PrintedRelay        m_relay;
    std::string         m_line_key;                          // the key the line was dialled with; empty when it is not held
    PrintedRelay::State m_line{PrintedRelay::State::Off};
    nlohmann::json      m_links = nlohmann::json::array();   // as the relay lists them: id, name, created, seen
    int                 m_links_max{5};
    std::string         m_new_link_url, m_new_link_name;     // never written anywhere
    std::string         m_pair_url;                          // the QR's contents while it is shown; never written anywhere
    long long           m_pair_expires{0};
    nlohmann::json      m_devices = nlohmann::json::array(); // as the relay lists them: id, name, kind, created, seen
    std::map<std::string, std::string> m_printer_names; // printer_key(serial) -> name, as the relay keeps them
    nlohmann::json                     m_printer_list = nlohmann::json::array(); // as the relay lists them: printer, name, model
    bool                               m_names_heard{false};
    std::string                        m_records_seen; // the last "the account keeps" line, so it is logged only when it changes
    bool                               m_plan_heard{false}; // the account answered in this run
    int                                m_sign_ins{0};
    std::shared_ptr<wxTimer>           m_library_timer;  // asks for the library's changes every two minutes
};

} // namespace GUI
} // namespace Slic3r
