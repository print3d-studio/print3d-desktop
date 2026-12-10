#include "Notebook.hpp"

//#ifdef _WIN32

#include "GUI_App.hpp"
#include "wxExtensions.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"

//BBS set font size

#include <wx/bookctrl.h>
#include <cmath>
#include <cstddef>
#include <utility>
#include <string>
#include <algorithm>
#include <wx/button.h>
#include <wx/colour.h>
#include <wx/cursor.h>
#include <wx/dcclient.h>
#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/sizer.h>
#include <wx/window.h>
#include <boost/log/trivial.hpp>
#define P3D_STEP2() BOOST_LOG_TRIVIAL(warning) << "printed startup: " << __FILE__ << " line " << __LINE__

wxDEFINE_EVENT(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED, wxCommandEvent);

// printed: the top bar. Wordmark left, the tabs in a centred pill ("bubble"), page actions and
// the Settings gear right. Colours are the prototype's translucent whites flattened onto #050607,
// because a wx control cannot blend with what is behind it. These are the dark ones; StateColor.cpp has what each
// is in light, so a colour that is drawn without a StateColor goes through p3d() first.
namespace {
const wxColour P3D_BAR_BG      (5, 6, 7);       // #050607
const wxColour P3D_BUBBLE_BG   (16, 17, 18);    // rgba(255,255,255,0.045) on the bar
const wxColour P3D_BUBBLE_LINE (30, 31, 32);    // rgba(255,255,255,0.10)
const wxColour P3D_TAB_HOVER   (26, 27, 28);
const wxColour P3D_TAB_ON_BG   (50, 52, 54);    // the gray button, as everywhere (Ian, 2026-12-07: no green outlines)
const wxColour P3D_TAB_ON_LINE (82, 84, 87);
const wxColour P3D_TEXT        (244, 245, 245); // #F4F5F5
const wxColour P3D_TEXT_MUTED  (163, 169, 173); // #A3A9AD
const wxColour P3D_TEXT_ON     (244, 245, 245); // the icon beside it is green
const wxColour P3D_GEAR_BG     (22, 23, 24);    // rgba(255,255,255,0.07)
const wxColour P3D_GEAR_LINE   (40, 41, 42);    // rgba(255,255,255,0.14)

const int P3D_BAR_HEIGHT  = 58;
const int P3D_TAB_HEIGHT  = 36;
const int P3D_BUBBLE_PAD  = 5;
const int P3D_SIDE_PAD    = 18;
const int P3D_LOGO_HEIGHT = 17;

wxColour p3d(const wxColour& dark) { return StateColor::darkModeColorFor(dark); }

bool p3d_has_on_icon(const std::string& icon) { return icon.rfind("p3d_tab_", 0) == 0; }
}

ButtonsListCtrl::ButtonsListCtrl(wxWindow *parent, wxBoxSizer* side_tools) :
    wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTAB_TRAVERSAL)
{
#ifdef __WINDOWS__
    SetDoubleBuffered(true);
#endif //__WINDOWS__

    SetBackgroundColour(p3d(P3D_BAR_BG));
    SetBackgroundStyle(wxBG_STYLE_PAINT);

    m_btn_margin  = FromDIP(4); // gap between two tabs
    m_line_margin = 0;

    m_logo = ScalableBitmap(this, "p3d_wordmark", P3D_LOGO_HEIGHT);

    m_sizer = new wxBoxSizer(wxHORIZONTAL);
    this->SetSizer(m_sizer);

    // [0] left spacer: holds the wordmark, and is kept as wide as the right-hand group so the
    //     bubble sits in the middle of the window, not the middle of the leftover space.
    m_sizer->Add(0, FromDIP(P3D_BAR_HEIGHT), 0);
    // [1] stretch
    m_sizer->AddStretchSpacer(1);
    // [2] the tab buttons; the bubble is painted behind them in OnPaint().
    //     No sizer gap: a hidden tab would still leave its gap behind. Each button carries
    //     half the 4px gap on either side instead, and the bubble's side padding allows for it.
    m_buttons_sizer = new wxFlexGridSizer(1, 0, 0);
    m_sizer->Add(m_buttons_sizer, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(P3D_BUBBLE_PAD) - m_btn_margin / 2);
    // [3] stretch
    m_sizer->AddStretchSpacer(1);
    // [4] right spacer: makes up the difference when the wordmark side is the wider one.
    m_sizer->Add(0, 0, 0);

    if (side_tools != NULL) {
        for (size_t idx = 0; idx < side_tools->GetItemCount(); idx++) {
            wxSizerItem* item = side_tools->GetItem(idx);
            wxWindow* item_win = item->GetWindow();
            if (item_win) {
                item_win->Reparent(this);
            }
        }
        m_side_tools = side_tools;
        m_sizer->Add(side_tools, 0, wxALIGN_CENTER_VERTICAL);
    }

    m_gear = new Button(this, wxString(), "p3d_gear", wxNO_BORDER, 18);
    m_gear->SetCornerRadius(FromDIP(20));
    m_gear->SetMinSize(FromDIP(wxSize(40, 40)));
    m_gear->SetBackgroundColour(p3d(P3D_BAR_BG));
    m_gear->SetBackgroundColor(StateColor(
        std::pair{P3D_GEAR_LINE, (int) StateColor::Hovered},
        std::pair{P3D_GEAR_BG, (int) StateColor::Normal}));
    m_gear->SetBorderWidth(1);
    m_gear->SetBorderColor(StateColor(std::pair{P3D_GEAR_LINE, (int) StateColor::Normal}));
    m_gear->SetToolTip(_L("Settings"));
    m_sizer->Add(m_gear, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(P3D_SIDE_PAD));

    this->Bind(wxEVT_PAINT, &ButtonsListCtrl::OnPaint, this);
    this->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { UpdateLayout(); e.Skip(); });
    // printed: the wordmark on the left is a way home, as on most sites (Ian, 2026-12-04).
    this->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        const wxRect logo(FromDIP(P3D_SIDE_PAD), 0, m_logo.GetBmpWidth() + FromDIP(8), GetSize().y);
        if (logo.Contains(e.GetPosition()) && Slic3r::GUI::wxGetApp().mainframe != nullptr)
            Slic3r::GUI::wxGetApp().mainframe->request_select_tab(wxString(TAB_ID_HOME));
        e.Skip();
    });
    this->Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        const wxRect logo(FromDIP(P3D_SIDE_PAD), 0, m_logo.GetBmpWidth() + FromDIP(8), GetSize().y);
        SetCursor(logo.Contains(e.GetPosition()) ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        e.Skip();
    });
    Bind(wxEVT_SYS_COLOUR_CHANGED, [](auto& e){
    });
}

// printed: with printed Pro on, the wordmark carries a green PRO.
void ButtonsListCtrl::SetPro(bool pro)
{
    if (pro == m_pro)
        return;
    m_pro  = pro;
    m_logo = ScalableBitmap(this, pro ? "p3d_wordmark_pro" : "p3d_wordmark", P3D_LOGO_HEIGHT);
    UpdateLayout();
    Refresh();
}

// printed: dark or light was changed in Settings.
void ButtonsListCtrl::Restyle()
{
    SetBackgroundColour(p3d(P3D_BAR_BG));
    m_logo = ScalableBitmap(this, m_pro ? "p3d_wordmark_pro" : "p3d_wordmark", P3D_LOGO_HEIGHT);
    if (m_gear != nullptr) {
        m_gear->SetBackgroundColour(p3d(P3D_BAR_BG));
        SetGearActive(m_gear_active);
    }
    for (size_t i = 0; i < m_pageButtons.size(); ++i) {
        m_pageButtons[i]->SetBackgroundColour(p3d(P3D_BUBBLE_BG));
        if (!m_pageIcons[i].empty())
            m_pageButtons[i]->SetIcon(wxString::FromUTF8(m_pageIcons[i]));
        StyleTab(i, int(i) == m_selection);
    }
    UpdateLayout();
    Refresh();
}

void ButtonsListCtrl::SetGearActive(bool active)
{
    m_gear_active = active;
    if (m_gear == nullptr)
        return;
    m_gear->SetBackgroundColor(active ?
        StateColor(std::pair{P3D_TAB_ON_BG, (int) StateColor::Normal}) :
        StateColor(std::pair{P3D_GEAR_LINE, (int) StateColor::Hovered}, std::pair{P3D_GEAR_BG, (int) StateColor::Normal}));
    m_gear->SetBorderColor(StateColor(std::pair{active ? P3D_TAB_ON_LINE : P3D_GEAR_LINE, (int) StateColor::Normal}));
    m_gear->SetIcon(wxString(active ? "p3d_gear_on" : "p3d_gear"));
    m_gear->Refresh();
}

// Keeps the bubble centred in the window: both outer groups are padded to the same width.
void ButtonsListCtrl::UpdateLayout()
{
    if (m_in_layout || m_sizer->GetItemCount() < 5)
        return;
    m_in_layout = true;

    int right = FromDIP(P3D_SIDE_PAD);
    if (m_gear != nullptr && m_gear->IsShown())
        right += m_gear->GetMinSize().GetWidth();
    if (m_side_tools != nullptr)
        right += m_side_tools->CalcMin().GetWidth();
    const int left = FromDIP(P3D_SIDE_PAD + 4) + m_logo.GetBmpWidth() + FromDIP(16);
    const int side = std::max(left, right);

    m_sizer->GetItem(size_t(0))->SetMinSize(side, FromDIP(P3D_BAR_HEIGHT));
    m_sizer->GetItem(size_t(4))->SetMinSize(side - right, 0);
    m_sizer->Layout();
    Refresh();

    m_in_layout = false;
}

void ButtonsListCtrl::OnPaint(wxPaintEvent&)
{
    const wxSize sz = GetSize();
    wxAutoBufferedPaintDC dc(this);

    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(p3d(P3D_BAR_BG)));
    dc.DrawRectangle(0, 0, sz.x, sz.y);

    if (m_logo.bmp().IsOk())
        dc.DrawBitmap(m_logo.bmp(), FromDIP(P3D_SIDE_PAD + 4), (sz.y - m_logo.GetBmpHeight()) / 2, true);

    // The bubble: one pill around every visible tab button.
    const wxPoint pos  = m_buttons_sizer->GetPosition();
    const wxSize  size = m_buttons_sizer->GetSize();
    if (size.x > 0 && size.y > 0) {
        const int pad_y = FromDIP(P3D_BUBBLE_PAD);
        const int pad_x = pad_y - m_btn_margin / 2;
        wxRect rc(pos.x - pad_x, pos.y - pad_y, size.x + 2 * pad_x, size.y + 2 * pad_y);
        wxGCDC gdc(dc);
        gdc.SetPen(wxPen(p3d(P3D_BUBBLE_LINE), 1));
        gdc.SetBrush(wxBrush(p3d(P3D_BUBBLE_BG)));
        gdc.DrawRoundedRectangle(rc, rc.height / 2.0);
    }
}

void ButtonsListCtrl::UpdateMode()
{
    //m_mode_sizer->SetMode(Slic3r::GUI::wxGetApp().get_mode());
}

void ButtonsListCtrl::Rescale()
{
    //m_mode_sizer->msw_rescale();
    int em = em_unit(this);
    for (Button* btn : m_pageButtons) {
        btn->SetMinSize(wxSize(-1, FromDIP(P3D_TAB_HEIGHT)));
        btn->Rescale();
    }

    // BBS: no gap
    //m_btn_margin = std::lround(0.3 * em);
    //m_line_margin = std::lround(0.1 * em);
    //m_buttons_sizer->SetVGap(m_btn_margin);
    //m_buttons_sizer->SetHGap(m_btn_margin);

    UpdateLayout();
}

void ButtonsListCtrl::StyleTab(size_t n, bool on)
{
    if (n >= m_pageButtons.size())
        return;
    Button* btn = m_pageButtons[n];
    if (on) {
        btn->SetBackgroundColor(StateColor(std::pair{P3D_TAB_ON_BG, (int) StateColor::Normal}));
        btn->SetBorderColor(StateColor(std::pair{P3D_TAB_ON_LINE, (int) StateColor::Normal}));
        btn->SetTextColor(StateColor(std::pair{P3D_TEXT_ON, (int) StateColor::Normal}));
    } else {
        btn->SetBackgroundColor(StateColor(
            std::pair{P3D_TAB_HOVER, (int) StateColor::Hovered},
            std::pair{P3D_BUBBLE_BG, (int) StateColor::Normal}));
        btn->SetBorderColor(StateColor(
            std::pair{P3D_TAB_HOVER, (int) StateColor::Hovered},
            std::pair{P3D_BUBBLE_BG, (int) StateColor::Normal}));
        btn->SetTextColor(StateColor(
            std::pair{P3D_TEXT, (int) StateColor::Hovered},
            std::pair{P3D_TEXT_MUTED, (int) StateColor::Normal}));
    }
    const std::string& icon = m_pageIcons[n];
    if (p3d_has_on_icon(icon))
        btn->SetIcon(wxString::FromUTF8(on ? icon + "_on" : icon));
    btn->Refresh();
}

void ButtonsListCtrl::SetSelection(int sel)
{
    // printed: a page whose button is hidden lights up the tab it belongs to instead
    // (Preview is part of Prepare).
    if (sel >= 0 && sel < static_cast<int>(m_pageShownAs.size()) && m_pageShownAs[sel] >= 0)
        sel = m_pageShownAs[sel];

    if (m_selection == sel && sel >= 0 && sel < static_cast<int>(m_pageButtons.size()))
        return;
    if (m_selection >= 0 && m_selection < static_cast<int>(m_pageButtons.size()))
        StyleTab(size_t(m_selection), false);

    if (sel < 0 || sel >= static_cast<int>(m_pageButtons.size())) {
        m_selection = -1;
        Refresh();
        return;
    }

    m_selection = sel;
    StyleTab(size_t(m_selection), true);

    Refresh();
}

// printed: keep a page in the book but take its button off the bar. `shown_as` is the page
// whose tab lights up while the hidden page is selected, or -1 for none.
void ButtonsListCtrl::SetPageHidden(size_t n, bool hidden, int shown_as)
{
    if (n >= m_pageButtons.size())
        return;
    m_pageButtons[n]->Show(!hidden);
    m_pageShownAs[n] = hidden ? shown_as : -1;
    UpdateLayout();
}

bool ButtonsListCtrl::IsPageHidden(size_t n) const
{
    return n < m_pageButtons.size() && !m_pageButtons[n]->IsShown();
}

bool ButtonsListCtrl::InsertPage(size_t n, const wxString &text, bool bSelect /* = false*/, const std::string &bmp_name /* = ""*/, const wxBitmap &bmp /* = wxNullBitmap */)
{
    P3D_STEP2();
    Button * btn = new Button();
#ifdef __WXOSX__
    P3D_STEP2();
    btn->SetBackgroundStyle(wxBG_STYLE_TRANSPARENT); // else the end tabs' square corners poke out of the bubble's round ends (only allowed before Create)
#endif
    btn->Create(this, text, bmp_name, wxNO_BORDER, 17);
    P3D_STEP2();
    btn->SetCornerRadius(FromDIP(P3D_TAB_HEIGHT / 2));
    P3D_STEP2();
    btn->SetBorderWidth(1);
    P3D_STEP2();
    btn->SetBackgroundColour(p3d(P3D_BUBBLE_BG));
    P3D_STEP2();
    btn->SetFont(Label::Body_13);
    P3D_STEP2();
    btn->SetPaddingSize(FromDIP(wxSize(16, 0)));

    P3D_STEP2();
    if (bmp_name.empty() && bmp.IsOk())
        btn->SetIcon(bmp);

    P3D_STEP2();
    btn->SetIconSpacing(FromDIP(7));
    P3D_STEP2();
    btn->SetMinSize(wxSize(-1, FromDIP(P3D_TAB_HEIGHT)));

    P3D_STEP2();
    btn->Bind(wxEVT_BUTTON, [this, btn](wxCommandEvent& event) {
        if (auto it = std::find(m_pageButtons.begin(), m_pageButtons.end(), btn); it != m_pageButtons.end()) {
            auto sel = it - m_pageButtons.begin();
            //do it later
            //SetSelection(sel);
            
            wxCommandEvent evt = wxCommandEvent(wxCUSTOMEVT_NOTEBOOK_SEL_CHANGED);
            evt.SetId(sel);
            wxPostEvent(this->GetParent(), evt);
        }
    });
    P3D_STEP2();
    m_pageButtons.insert(m_pageButtons.begin() + n, btn);
    P3D_STEP2();
    m_pageLabels.insert(m_pageLabels.begin() + n, text); // ORCA
    m_pageIcons.insert(m_pageIcons.begin() + n, bmp_name);
    // Indices stored in m_pageShownAs point at pages; keep them right across the insertion.
    P3D_STEP2();
    for (int& shown_as : m_pageShownAs)
        if (shown_as >= static_cast<int>(n))
            ++shown_as;
    P3D_STEP2();
    m_pageShownAs.insert(m_pageShownAs.begin() + n, -1);
    P3D_STEP2();
    if (m_selection >= static_cast<int>(n))
        ++m_selection;
    P3D_STEP2();
    m_buttons_sizer->Insert(n, btn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, m_btn_margin / 2);
    P3D_STEP2();
    m_buttons_sizer->SetCols(m_buttons_sizer->GetCols() + 1);
    P3D_STEP2();
    StyleTab(n, false);
    P3D_STEP2();
    UpdateLayout();
    P3D_STEP2();
    return true;
}

// printed: draws a page's tab after every other tab, whatever its place in the book. The
// pages keep their numbers (much of the app selects them by number); only the bar changes.
void ButtonsListCtrl::ShowPageLast(size_t n)
{
    if (n >= m_pageButtons.size())
        return;
    Button* btn = m_pageButtons[n];
    m_buttons_sizer->Detach(btn);
    size_t at = m_buttons_sizer->GetItemCount();
    if (m_overflow_button != nullptr && m_buttons_sizer->GetItem(m_overflow_button) != nullptr)
        --at;
    m_buttons_sizer->Insert(at, btn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, m_btn_margin / 2);
    Layout();
}

void ButtonsListCtrl::RemovePage(size_t n)
{
    if (n >= m_pageButtons.size())
        return;

    if (m_selection == static_cast<int>(n))
        m_selection = -1;
    else if (m_selection > static_cast<int>(n))
        --m_selection;

    Button* btn = m_pageButtons[n];
    m_pageButtons.erase(m_pageButtons.begin() + n);
    m_pageLabels.erase(m_pageLabels.begin() + n); // ORCA
    m_pageIcons.erase(m_pageIcons.begin() + n);
    m_pageShownAs.erase(m_pageShownAs.begin() + n);
    for (int& shown_as : m_pageShownAs) {
        if (shown_as == static_cast<int>(n))
            shown_as = -1;
        else if (shown_as > static_cast<int>(n))
            --shown_as;
    }
    m_buttons_sizer->Detach(btn); // by button: the bar may show a tab out of page order (ShowPageLast)
#if __WXOSX__
    RemoveChild(btn);
#else
    btn->Reparent(nullptr);
#endif
    btn->Destroy();
    UpdateLayout();
}

bool ButtonsListCtrl::SetPageImage(size_t n, const std::string& bmp_name) const
{
    if (n >= m_pageButtons.size())
        return false;
     
    // BBS
    //return m_pageButtons[n]->SetBitmap_(bmp_name);
    ScalableBitmap bitmap(NULL, bmp_name);
    //m_pageButtons[n]->SetBitmap_(bitmap);
    return true;
}

void ButtonsListCtrl::SetPageText(size_t n, const wxString& strText)
{
    Button* btn = m_pageButtons[n];
    btn->SetLabel(strText);
    if(!strText.empty())  // ORCA
        m_pageLabels[n] = strText;
}

// ORCA
void ButtonsListCtrl::SetCompact(size_t n, bool compact)
{
    if (n >= m_pageButtons.size())
        return;
    Button* btn = m_pageButtons[n];
    btn->SetPaddingSize(FromDIP(wxSize(compact ? 11 : 16, 0)));
    btn->SetMinSize(wxSize(-1, FromDIP(P3D_TAB_HEIGHT)));
    btn->SetLabel(compact ? "" : m_pageLabels[n]);
    UpdateLayout();
}

wxString ButtonsListCtrl::GetPageText(size_t n) const
{
    Button* btn = m_pageButtons[n];
    return btn->GetLabel();
}

// ORCA
wxString ButtonsListCtrl::GetPageLabel(size_t n) const
{
    return n < m_pageLabels.size() ? m_pageLabels[n] : wxString();
}

// ORCA
void ButtonsListCtrl::SetOverflowButton(wxWindow* button)
{
    if (m_overflow_button == button)
        return;

    if (m_overflow_button != nullptr) {
        m_buttons_sizer->Detach(m_overflow_button);
        m_buttons_sizer->SetCols(std::max(1, m_buttons_sizer->GetCols() - 1));
    }

    m_overflow_button = button;

    if (m_overflow_button != nullptr)
        // Among the tab buttons, at the end of the bubble, so the fixed outer layout
        // (spacer, stretch, bubble, stretch, spacer, tools, gear) keeps its item indices.
        m_buttons_sizer->Add(m_overflow_button, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, m_btn_margin / 2);

    if (m_overflow_button != nullptr)
        m_buttons_sizer->SetCols(m_buttons_sizer->GetCols() + 1);
    UpdateLayout();
}

//#endif // _WIN32

void Notebook::Init()
{
    // We don't need any border as we don't have anything to separate the
    // page contents from.
    SetInternalBorder(0);

    // No effects by default.
    m_showEffect = m_hideEffect = wxSHOW_EFFECT_NONE;

    m_showTimeout = m_hideTimeout = 0;

    m_pageNames.clear();

    /* On Linux, Gstreamer wxMediaCtrl does not seem to get along well with
     * 32-bit X11 visuals (the overlay does not work).  Is this a wxWindows
     * bug?  Is this a Gstreamer bug?  No idea, but it is our problem ... 
     * and anyway, this transparency thing just isn't all that interesting,
     * so we just don't do it on Linux. 
     */
#ifndef __WXGTK__
    SetBackgroundStyle(wxBG_STYLE_TRANSPARENT);
#endif
}

// printed: temporary startup trace for the first Windows build.
void p3d_notebook_trace(const char* what, int n)
{
    BOOST_LOG_TRIVIAL(warning) << what << (n >= 0 ? " " + std::to_string(n) : std::string());
}
