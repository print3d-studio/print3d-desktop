#pragma once

#include <nlohmann/json.hpp>

#include <functional>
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

    void ask_code(const std::string& email);                        // emails a sign-in code
    void sign_in(const std::string& email, const std::string& code); // trades it for a key
    void sign_out();
    void rename(const std::string& name);
    void refresh();
    // Opens Stripe's page in the browser: to start PRINT3D Pro, or to manage or cancel it.
    // `not_open` is called instead when the relay has no billing yet.
    void checkout(std::function<void()> not_open);
    void manage();

private:
    PrintedAccount() = default;
    using Done = std::function<void(unsigned status, const nlohmann::json& body)>;
    void call(const char* method, const std::string& path, const nlohmann::json& body, Done done);
    void took(const nlohmann::json& account);
    void forget();
    void changed(const std::string& note = {});
    void watch_for_plan();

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
};

} // namespace GUI
} // namespace Slic3r
