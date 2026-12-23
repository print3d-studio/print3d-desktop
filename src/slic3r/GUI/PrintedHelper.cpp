#include "PrintedHelper.hpp"

#ifdef __APPLE__

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "PrintedHub.hpp"
#include "PrintedMenuBar.hpp"
#include "libslic3r/Utils.hpp"
#include "slic3r/Utils/MacDarkMode.hpp"

#include <boost/filesystem/path.hpp>

#include <wx/display.h>
#include <wx/frame.h>
#include <wx/sizer.h>
#include <wx/webview.h>

#include <algorithm>
#include <string>

namespace Slic3r {
namespace GUI {

namespace {

constexpr int kWidth  = 372; // the design's panel, in points
constexpr int kRadius = 22;
constexpr int kStartHeight = 486; // until the page says how tall it is

class HelperPanel : public wxFrame
{
public:
    HelperPanel()
        : wxFrame(nullptr, wxID_ANY, "PRINT3D", wxDefaultPosition, wxSize(kWidth, kStartHeight),
                  wxBORDER_NONE | wxFRAME_NO_TASKBAR | wxSTAY_ON_TOP)
    {
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        m_page      = new PrintedWebPage(this, "helper.html");
        sizer->Add(m_page, 1, wxEXPAND);
        SetSizer(sizer);
        printed_menubar_style_panel(GetHandle(), kRadius);
        Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
            if (e.CanVeto()) { e.Veto(); close(); } else e.Skip();
        });
    }

    void toggle(const PrintedMenuBarRect& item)
    {
        if (IsShown()) {
            close();
            return;
        }
        m_item = item;
        place();
        Show();
        printed_menubar_style_panel(GetHandle(), kRadius); // the window exists for certain now
        printed_menubar_show_panel(GetHandle());
        printed_menubar_highlight(true);
        // A click anywhere else closes it, as a menu does.
        printed_menubar_watch_outside(GetHandle(), [this] { if (IsShown()) close(); });
        repaint();
        // Fresh figures the moment it opens; the page then follows the printer like any other.
        if (wxWebView* view = m_page->browser())
            view->RunScript("window.P3DHelperOpened&&window.P3DHelperOpened()");
    }

    void set_height(int h)
    {
        h = std::clamp(h, 120, 900);
        if (h == m_height)
            return;
        m_height = h;
        if (IsShown())
            place();
        else
            SetSize(wxSize(kWidth, m_height));
    }

    void close()
    {
        printed_menubar_unwatch();
        Hide();
        printed_menubar_highlight(false);
    }

private:
    // Under the mark, its left edge lined up with it as the system's menus are, kept on the screen.
    void place()
    {
        const wxPoint at(m_item.x, m_item.y + m_item.h + 6);
        int           di   = wxDisplay::GetFromPoint(wxPoint(m_item.x + m_item.w / 2, m_item.y + m_item.h / 2));
        const wxRect  area = wxDisplay(di == wxNOT_FOUND ? 0u : unsigned(di)).GetGeometry();
        const int     x    = std::clamp(at.x, area.GetLeft() + 8, std::max(area.GetLeft() + 8, area.GetRight() - kWidth - 8));
        SetSize(x, at.y, kWidth, m_height);
        Layout();
    }

    void repaint()
    {
        wxWebView* view = m_page->browser();
        if (view == nullptr)
            return;
        view->Refresh();
        if (void* backend = view->GetNativeBackend())
            WKWebView_force_display(backend);
        view->Update();
    }

    PrintedWebPage*    m_page{nullptr};
    PrintedMenuBarRect m_item;
    int                m_height{kStartHeight};
};

HelperPanel* g_panel = nullptr;

} // namespace

void printed_helper_start()
{
    const std::string icon = (boost::filesystem::path(resources_dir()) / "images" / "printed_menubar@2x.png").string();
    printed_menubar_install(icon, [](const PrintedMenuBarRect& item) {
        // The panel is made the first time it is asked for, and then kept so it opens at once.
        if (g_panel == nullptr)
            g_panel = new HelperPanel();
        g_panel->toggle(item);
    });
}

void printed_helper_stop()
{
    printed_menubar_remove();
    if (g_panel != nullptr) {
        g_panel->Destroy();
        g_panel = nullptr;
    }
}

void printed_helper_message(const nlohmann::json& data)
{
    const std::string what = data.value("do", std::string());
    if (g_panel == nullptr)
        return;
    if (what == "size" && data.contains("h") && data["h"].is_number())
        g_panel->set_height(data["h"].get<int>());
    else if (what == "close")
        g_panel->close();
    else if (what == "raise") {
        // Open PRINT3D, Live View, Settings: close the panel and bring the main window forward.
        g_panel->close();
        if (MainFrame* frame = wxGetApp().mainframe) {
            if (frame->IsIconized())
                frame->Iconize(false);
            frame->Show();
            frame->Raise();
        }
    }
}

} // namespace GUI
} // namespace Slic3r

#else

namespace Slic3r {
namespace GUI {
void printed_helper_start() {}
void printed_helper_stop() {}
void printed_helper_message(const nlohmann::json&) {}
} // namespace GUI
} // namespace Slic3r

#endif
