#include "PrintedUpdate.hpp"
#include "Widgets/StateColor.hpp"

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "Plater.hpp"
#include "PrintedHub.hpp"
#include "PrintedPolicy.hpp"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Utils.hpp"

#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>

#include <wx/dialog.h>
#include <wx/sizer.h>
#include <wx/utils.h>

#include <algorithm>
#include <thread>

namespace Slic3r {
namespace GUI {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

const char* const SEEN = "printed_update_seen"; // the newest version the window has been shown for

class PrintedUpdateDialog : public wxDialog
{
public:
    // One that is needed has no close button: its own buttons are Update Now and Quit.
    PrintedUpdateDialog(wxWindow* parent, size_t notes, bool required)
        : wxDialog(parent, wxID_ANY, _L("Update"), wxDefaultPosition, wxDefaultSize, required ? wxCAPTION : wxDEFAULT_DIALOG_STYLE)
    {
        SetBackgroundColour(StateColor::darkModeColorFor(wxColour(5, 6, 7)));
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(new PrintedWebPage(this, "update.html"), 1, wxEXPAND);
        SetSizer(sizer);
        SetClientSize(FromDIP(wxSize(480, 330 + 30 * static_cast<int>(std::clamp<size_t>(notes, 1, 6)))));
        CentreOnParent();
    }
};

// Another window is asking the user something.
bool something_open()
{
    for (wxWindow* w : wxTopLevelWindows)
        if (auto* d = dynamic_cast<wxDialog*>(w); d != nullptr && d->IsModal())
            return true;
    return false;
}

} // namespace

PrintedUpdate& PrintedUpdate::get()
{
    // Never destroyed: its threads may still be at work when the app ends.
    static PrintedUpdate* update = new PrintedUpdate();
    return *update;
}

PrintedUpdate::PrintedUpdate()
{
    m_timer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { tick(); });
    m_timer.Start(4000);
    std::thread([] { PrintedUpdater::clear_leftovers(); }).detach();
}

json PrintedUpdate::state() const
{
    json out = {{"current", printed_version}, {"state", m_state}, {"error", m_error}};
    if (newer()) {
        out["version"]  = m_release.version;
        out["notes"]    = m_release.notes;
        out["required"] = m_release.required;
        out["installs"] = m_release.installs;
        out["size"]     = m_release.size;
        out["done"]     = m_done;
    }
    return out;
}

void PrintedUpdate::tell() { PrintedHub::get().tell_pages({{"type", "update"}, {"update", state()}}); }

void PrintedUpdate::hello()
{
    if (m_looked == Clock::time_point{})
        look(false);
}

void PrintedUpdate::look(bool asked)
{
    m_asked = m_asked || asked;
    if (m_state == "downloading" || m_state == "installing" || m_state == "ready") {
        tell();
        return;
    }
    if (asked) {
        m_state = "looking";
        m_error.clear();
        tell();
    }
    if (m_looking)
        return;
    m_looking = true;
    m_looked  = Clock::now();
    PrintedUpdater::look({printed_update_url, printed_update_url_2}, printed_version, [this](bool reached, PrintedRelease newest) {
        if (wxTheApp == nullptr)
            return;
        wxTheApp->CallAfter([this, reached, newest] {
            m_looking        = false;
            const bool asked = m_asked;
            m_asked          = false;
            if (m_state == "downloading" || m_state == "installing" || m_state == "ready")
                return;
            if (reached)
                m_release = PrintedUpdater::later(newest.version, printed_version) ? newest : PrintedRelease();
            // A look nobody asked for says nothing when it finds nothing.
            m_state = !asked ? "" : !reached ? "offline" : newer() ? "" : "latest";
            m_error.clear();
            if (newer() && (asked || m_release.required || wxGetApp().app_config->get(SEEN) != m_release.version))
                m_want = true;
            tell();
            tick();
        });
    });
}

void PrintedUpdate::tick()
{
    if (wxGetApp().is_closing())
        return;
    if (m_want)
        show();
    // The app can stay open for days.
    if (!m_looking && m_looked != Clock::time_point{} && Clock::now() - m_looked > std::chrono::hours(6))
        look(false);
}

void PrintedUpdate::show()
{
    MainFrame* frame = wxGetApp().mainframe;
    // Not over another question, nor over the first-run setup; asked again in a few seconds.
    if (m_close || !newer()) {
        m_want = false;
        return;
    }
    if (frame == nullptr || !frame->IsShown() || something_open())
        return;
    m_want = false;
    if (wxGetApp().app_config->get(SEEN) != m_release.version)
        wxGetApp().app_config->set(SEEN, m_release.version);
    PrintedUpdateDialog dialog(frame, m_release.notes.size(), m_release.required);
    // (The page asks through the hub; the flag covers a request still on its way when the window has gone.)
    auto open = std::make_shared<bool>(true);
    m_close   = [open, &dialog] {
        if (*open && dialog.IsModal())
            dialog.EndModal(wxID_OK);
    };
    dialog.ShowModal();
    *open   = false;
    m_close = nullptr;
    if (m_state == "failed") {
        m_state.clear();
        m_error.clear();
        tell();
    }
}

void PrintedUpdate::close()
{
    if (m_close)
        m_close();
}

void PrintedUpdate::fetch()
{
    if (!newer() || m_state == "downloading" || m_state == "installing" || m_state == "ready")
        return;
    if (!m_release.installs) {
        // Only ever one of printed's own places (PrintedUpdater::parse).
        wxLaunchDefaultBrowser(wxString::FromUTF8(m_release.url));
        if (!m_release.required)
            close();
        return;
    }
    m_state = "downloading";
    m_error.clear();
    m_done = 0;
    tell();
    const std::string folder = (boost::filesystem::path(data_dir()) / "printed" / "update").string();
    auto              last   = std::make_shared<Clock::time_point>();
    m_updater.fetch(
        m_release, folder,
        [this, last](std::uint64_t done, bool installing) {
            // Often enough for a bar that moves; the pages have other things to do.
            const auto now = Clock::now();
            if ((!installing && now - *last < std::chrono::milliseconds(250)) || wxTheApp == nullptr)
                return;
            *last = now;
            wxTheApp->CallAfter([this, done, installing] {
                if (m_state != "downloading" && m_state != "installing")
                    return;
                m_done = done;
                if (installing)
                    m_state = "installing";
                tell();
            });
        },
        [this](std::string error) {
            if (wxTheApp == nullptr)
                return;
            wxTheApp->CallAfter([this, error] {
                m_state = error.empty() ? "ready" : error == "stopped" ? "" : "failed";
                m_error = error == "stopped" ? std::string() : error;
                // The user went on working meanwhile: the window comes back to say it is ready, or that it failed.
                if (!m_close && m_state != "")
                    m_want = true;
                tell();
            });
        });
}

void PrintedUpdate::restart()
{
    if (m_state != "ready")
        return;
    Plater* plater = wxGetApp().plater();
    if (PrintedHub::get().has_job() || (plater != nullptr && plater->is_background_process_slicing())) {
        m_error = "PRINT3D is slicing or sending a file. Wait until it is done.";
        tell();
        return;
    }
    m_error.clear();
    close();
    // After the window has gone: closing the app may ask about an unsaved project, and the answer may be Cancel.
    wxGetApp().CallAfter([this] {
        m_install = true;
        if (wxGetApp().mainframe == nullptr || !wxGetApp().mainframe->Close()) {
            m_install = false;
            m_want    = m_release.required;
        }
    });
}

void PrintedUpdate::message(const std::string& what)
{
    if (what == "check")
        look(true);
    else if (what == "show") {
        m_want = newer();
        // Not from inside the page's own message.
        wxGetApp().CallAfter([this] { tick(); });
    } else if (what == "go")
        fetch();
    else if (what == "stop")
        m_updater.stop();
    else if (what == "restart")
        restart();
    else if (what == "later")
        close();
    else if (what == "quit") {
        close();
        wxGetApp().CallAfter([this] {
            if (wxGetApp().mainframe != nullptr && !wxGetApp().mainframe->Close())
                m_want = m_release.required;
        });
    }
}

void PrintedUpdate::finish()
{
    m_timer.Stop();
    m_updater.stop();
    if (m_install && !m_updater.swap_and_reopen())
        BOOST_LOG_TRIVIAL(error) << "printed update: it could not be put in place; the old version stays";
}

} // namespace GUI
} // namespace Slic3r
