#pragma once

#include "slic3r/Utils/PrintedFinder.hpp"
#include "slic3r/Utils/PrintedModels.hpp"

#include <wx/panel.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class wxWebView;
class wxWindow;

namespace Slic3r {

class PrintedLink;
class PrintedK2Link;
class Http;
class PrintedUpload;

namespace GUI {

// printed's printer side on the desktop: owns the connection to the printer (PrintedLink),
// remembers the printer between runs, and passes messages between the connection and
// printed's web pages (resources/web/printed). The pages run the same hub logic as the
// phone app (hubcore.js); this class is the desktop counterpart of `Direct` in Direct.swift.
//
// All members are used on the GUI thread only.
class PrintedHub
{
public:
    static PrintedHub& get();

    // Opens the saved connection, if a printer has been set up. Safe to call more than once.
    void start_if_configured();

    // Pages that want the printer's reports and the connection state.
    void attach(wxWebView* view);
    void detach(wxWebView* view);

    // One message from a page (window.wx.postMessage), as JSON text.
    void on_message(const std::string& text);

    // Sends the recent projects to the pages ({type: "recent", list}). Home lists them; Orca's
    // own way of sending them (WebViewPanel::SendRecentList) did not reach printed's Home.
    void send_recent();

    // Home opened a calibration ("flow_ratio", "temperature", ...): its date is kept when that test is sent to the printer.
    void calibration_opened(const std::string& kind);

    // Sends one message to every page ({type: ...}; bridge.js hands it on).
    void tell_pages(const nlohmann::json& message) { broadcast(message); }

    // Tells the pages a button in the app's own top bar was pressed, such as "add_filament".
    void action(const std::string& name);
    // Dark or light was changed in Settings: the open pages take it at once.
    void theme_changed();
    // The printer the slicer is set to changed (first-run setup just finished): the pages get the
    // printer's facts again, so the connect screen starts from the maker picked there.
    void prepare_changed();
    // The printer picked in first-run setup ("Bambu Lab X2D"), told to the pages at once: the
    // slicer takes ~15 s to be set to it, and the connect screen should not wait for that.
    // returning: a member who signed in during setup (the Printer page leaves out the lessons and
    // finds the printers the account knows).
    void setup_picked(const std::string& printer_model, bool returning = false);
    // The slicer is now set up for it: the connect screen shows the printer and takes its code.
    void setup_done();

    // Messages that ask the app itself for something (open a tab, open Preferences, a changed
    // preference) are handed to this function; the main window sets it.
    using AppHandler = std::function<void(const std::string& command, const nlohmann::json& data)>;
    void set_app_handler(AppHandler handler) { m_app_handler = std::move(handler); }

    // printed's own on/off preferences, such as "preview_tab".
    bool pref(const std::string& key) const;

    // Listens, for the next 20 seconds, for printers announcing themselves on the local network.
    // Only listens: nothing is connected to. Pages are told as printers are heard ({type:"found"}).
    void look_for_printers();
    // Every printer heard so far: [{host, serial, model, name, lan_only}].
    const nlohmann::json& found_printers() const { return m_found; }

    // True once a printer has been set up (connected or not).
    bool has_printer() const { return configured(); }
    // The account or the plan changed: every page is told (as the "ai" message).
    void account_changed(const std::string& note);
    // On Free, only one printer is kept: the others are removed (Ian, 2026-12-12: "we can't have anyone getting free").
    void keep_plan_printers();
    // Signing out puts the account's printers away; signing in brings them back (see stash / unstash below).
    void account_state();
    // The account's printer names have come in (PrintedAccount::printer_names): an unnamed printer
    // takes the name the account keeps for it; one named only here gives the account its name.
    void printer_names_heard();
    // The account's filament library as the relay keeps it ([{uid, item, at, gone}]): a computer that
    // joins an account that already has spools takes the account's library (its own is kept as
    // library_before_account); one joining an empty account gives it its library. After that each
    // spool's newer change wins, both ways.
    void library_heard(const nlohmann::json& spools);
    // The account's records ([{scope, kind, data, at}]): each printer's print history (a union, newest 40) and
    // calibration dates (the latest of each), and the project list of every computer on the account.
    void records_heard(const nlohmann::json& records);
    // Every saved printer, the live one first: [{id, name, model, live}].
    nlohmann::json saved_printers(bool with_host = false) const;
    // Makes a saved printer the live one. Returns what is in the way, or an empty string.
    // A print sent with ASAP that has not reached its first layer loses its Sport request
    // when the live printer changes (only the live printer can be told): refused unless forced.
    std::string switch_printer(const std::string& id, bool force);
    int         printer_limit() const;
    // A key from PrintedModels.hpp ("x2d", "k2" and so on) or empty: the printer that was set up.
    std::string printer_model() const;
    // The live printer is a Creality K2 and Prepare is set up for it: printed sends to it itself,
    // so the slicer's own buttons treat it like a Bambu printer (Print, not Export G-code).
    bool k2_live() const;
    // True when Prepare is set to the same model as the live printer (what is sliced can print on it).
    bool prepares_live() const;

    // The sliced file waiting in the Send To Printer window: `job` is what the window shows
    // (name, plate, time, grams, filaments, "remote": the file's name on the printer) and
    // `file` is the sliced file on this computer. Nothing is sent until the window's page
    // asks for it ("printed_send_upload"), which only its Send And Print button does.
    void set_job(const nlohmann::json& job, const std::string& file);
    void clear_job();
    // Called when the window's page asks to be closed.
    void set_job_closer(std::function<void()> closer) { m_job_closer = std::move(closer); }
    // True while the Send To Printer window is open.
    bool has_job() const { return m_job.is_object(); }
    // The next Send To Printer window sends by itself if nothing stands in the way: the user
    // has told their AI to print, which is the confirmation.
    void send_next_job_unasked(const nlohmann::json& picks = nlohmann::json()) { m_next_job_auto = true; m_next_job_picks = picks; }
    // The AI named spools for a filament or two: filament index -> slot number (0 = A1).
    // How the last send went, as the window reported it: {state, text}, or null.
    const nlohmann::json& last_send() const { return m_last_send; }

    // Puts one of the pages' own requests (GET /api/state, POST /api/control ...) to a page
    // and hands back its answer; the pages hold the printer's state and the filament library.
    // `done` is called on the GUI thread, or never if no page answers.
    using PageAnswer = std::function<void(int status, const std::string& body)>;
    // The same for what every printer is doing (bridge.js, cards): also keeps the connections to the others going.
    void ask_cards(PageAnswer done);
    // For the paired phone away from home (Dec 14): the last cards the pages gave, asking for fresh ones on the way.
    nlohmann::json cards_for_phone();
    void ask_page(const std::string& method, const std::string& path, const std::string& body, PageAnswer done);

private:
    PrintedHub();

    void load();
    void save() const;
    bool configured() const;
    void connect();
    void watch_camera();
    // More than one printer: one is live (its connection and saved data are what every page
    // sees), the rest are parked in m_data["parked"] with what is their own.
    std::string    printer_name() const;
    void           park_live();
    bool           make_live(const std::string& id);
    nlohmann::json others_json() const;
    nlohmann::json m_cards_last = nlohmann::json::array();
    void           restart_pages();
    // After the pages saved the library: each spool gets an account-wide id and the time of its last
    // change; what changed goes to the account. Returns those changes.
    nlohmann::json library_stamp();
    void           remember(const nlohmann::json& printer, const nlohmann::json& store);
    bool           recall();
    // The account carries the printers (Ian, 2026-12-13): signing out puts every printer away under that account
    // (stash) and leaves this computer clean; signing in brings them back, up to the plan's limit (unstash), and
    // adds the account's printers heard on this network that this computer has never had (adopt_found).
    // Access codes stay in this computer's password store: a Bambu Lab printer new to this computer asks once.
    void           stash(const std::string& key);
    void           unstash(const std::string& key);
    void           adopt_found();
    bool           has_serial(const std::string& serial) const;
    // Sends a printer's history and calibration dates to the account when they differ from what it last had.
    void           records_send(const nlohmann::json& printer, const nlohmann::json& store);
    void           projects_send(const nlohmann::json& here);
    std::map<std::string, std::string> m_record_sent; // scope|kind -> what the account has (as last sent or heard)
    std::chrono::steady_clock::time_point m_no_saves_until{};
    mutable std::map<std::string, std::string> m_parked_codes; // parked printers' codes as last put in the password store
    void broadcast(const nlohmann::json& message);
    void call_app(const std::string& command, const nlohmann::json& data);
    nlohmann::json link_json() const;
    nlohmann::json info_json() const;

    void start_upload();

    // Printers heard announcing themselves on the local network while a setup screen is asking
    // ("printed_find"): [{host, serial, model, name, lan_only}], newest notice per serial number.
    std::unique_ptr<PrintedFinder> m_finder;
    nlohmann::json                 m_found = nlohmann::json::array();
    // The router gave the printer another address: while it cannot be reached it is listened for (a
    // Creality is asked for), and when it is heard somewhere else the connection follows it there. A Bambu
    // Lab printer is known by its serial number and then has to show the certificate it always had; a
    // Creality by its model and, once connected, its serial number.
    void                           look_again();
    void                           heard(const PrintedFinder::Printer& p);
    void                           back_to_old_address();
    int                            m_fails{0}, m_unsure{0};
    std::chrono::steady_clock::time_point m_next_look{};
    bool                           m_setup_pending = false; // first-run setup's choice is still being applied (the app takes no typing)
    bool                           m_setup_returning = false; // setup was a returning member's, until a printer is connected
    std::string                    m_setup_model;  // the printer picked in first-run setup (a model key), until the slicer is set to it
    std::string                    m_moved_from;   // a Creality's old address, until its serial number is confirmed at the new one
    std::vector<std::string>       m_not_there;    // addresses where another Creality of the same model was found

    // The printers that are not on screen, followed all the same for the phone's card and alerts: each has a connection of its
    // own that only listens. What it hears goes to one page (the first), which holds a hub for each (bridge.js).
    struct Other
    {
        std::unique_ptr<PrintedLink>   link;
        std::unique_ptr<PrintedK2Link> k2;
        std::string                    host, state;
        bool                           told{false};  // the page knows it
    };
    std::map<std::string, std::shared_ptr<Other>> m_others;
    wxWebView*                   m_others_view{nullptr};
    void                         follow_others();
    void                         tell_other(const nlohmann::json& message);
    nlohmann::json*              parked(const std::string& id);

    std::unique_ptr<PrintedLink> m_link;
    std::unique_ptr<PrintedK2Link> m_k2;   // a Creality K2: read-only, no access code
    // The live printer is a Creality (the K2 and its relatives): PrintedK2Link, no access code.
    bool is_k2() const { return printed_is_creality(printer_model()); }
    std::shared_ptr<PrintedUpload> m_upload;
    std::shared_ptr<Http>          m_k2_upload;  // a send to a K2 (HTTP to its port 80)
    bool                           m_k2_again{false}; // its connection dropped: a second try is about to start
    void start_k2_upload(const std::string& host, const std::string& remote, bool second);
    void k2_upload_dropped(int run, const std::string& host, const std::string& remote, bool second);
    std::atomic<int>             m_upload_run{0};   // which upload the callbacks belong to
    std::string                           m_cal_pending;    // the calibration Home opened last, until a print is sent
    std::chrono::steady_clock::time_point m_cal_pending_at;
    void                                  calibration_sent();
    nlohmann::json               m_job;             // null when no file is waiting
    std::string                  m_job_file;
    std::function<void()>        m_job_closer;
    bool                         m_next_job_auto{false};
    // A print was just started with Simple's ASAP answer: until this time, the first report of
    // a printed layer is answered by asking the printer for its Sport speed (once).
    std::chrono::steady_clock::time_point m_sport_until{};
    void                         sport_when_printing(const std::string& report);
    // A Bambu printer that reads its build plate says which one is on the bed: Prepare follows it.
    void                         plate_from_printer(const std::string& report);
    std::string                  m_plate_seen;      // "serial|plate id" last followed, so a plate chosen by hand afterwards stays
    std::string                  m_print_state;     // the printer's state as last reported
    nlohmann::json               m_next_job_picks;
    nlohmann::json               m_last_send;
    std::map<int, PageAnswer>    m_asked;           // requests put to a page, waiting for its answer
    int                          m_ask_id{0};
    std::vector<wxWebView*>      m_views;
    nlohmann::json               m_data;
    bool                m_code_unread{false}; // the password store has the live printer's code but would not give it
    mutable std::string m_stored_code; // the access code as last put in the password store      // what is kept on disk: the printer and the hub's saved data
    std::string                  m_state{"idle"};
    std::string                  m_error;
    bool                         m_started{false};
    AppHandler                   m_app_handler;
};

// A tab page showing one of printed's web pages.
class PrintedWebPage : public wxPanel
{
public:
    // `page` is a file name under resources/web/printed, such as "printer.html".
    PrintedWebPage(wxWindow* parent, const std::string& page);
    ~PrintedWebPage() override;
    wxWebView* browser() const { return m_browser; }

private:
    wxWebView* m_browser{nullptr};
};

} // namespace GUI
} // namespace Slic3r
