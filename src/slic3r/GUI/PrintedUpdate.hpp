#pragma once

#include "slic3r/Utils/PrintedUpdater.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <string>

#include <wx/timer.h>

namespace Slic3r {
namespace GUI {

// Updates, as the user meets them: the "Update available" window (once for each version; again
// and again for one that is needed), the card on Home, and Check For Updates in Settings > About.
// Everything here runs on the GUI thread. The pages are told as {type: "update", update: state()}.
class PrintedUpdate
{
public:
    static PrintedUpdate& get();

    // A page has loaded: looks for a newer version when it has been a while.
    void hello();
    // What the pages show: {current, state, version, notes, required, installs, size, done, error}.
    // version is there only when a newer one is out. state: "" | "looking" | "latest" | "offline" |
    // "downloading" | "installing" | "ready" | "failed".
    nlohmann::json state() const;
    // "check" | "show" | "go" | "stop" | "restart" | "later" | "quit", from a page.
    void message(const std::string& what);
    // The app is ending: the new version takes its place if the user pressed Restart.
    void finish();

private:
    PrintedUpdate();
    void look(bool asked);
    void tell();
    void tick();
    void show();
    void fetch();
    void restart();
    void close();
    bool newer() const { return !m_release.version.empty(); }

    PrintedUpdater        m_updater;
    PrintedRelease        m_release; // the newer version that is out; version is empty when there is none
    std::string           m_state, m_error;
    std::uint64_t         m_done{0};
    bool                  m_looking{false}, m_asked{false}, m_want{false}, m_install{false};
    std::chrono::steady_clock::time_point m_looked{}, m_told{};
    std::function<void()> m_close; // closes the window, while it is open
    wxTimer               m_timer;
};

} // namespace GUI
} // namespace Slic3r
