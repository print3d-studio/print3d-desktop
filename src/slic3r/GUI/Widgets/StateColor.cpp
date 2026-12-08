#include "StateColor.hpp"
#include <algorithm>
#include <cmath>
#include <wx/colour.h>
#include <map>
#include <tuple>
#include <wx/string.h>

static bool gDarkMode = false;

static bool operator<(wxColour const &l, wxColour const &r) { return l.GetRGBA() < r.GetRGBA(); }

// printed: dark values below are the printed palette (near-black surfaces, green accent, copper secondary).
static std::map<wxColour, wxColour> gDarkColors{
    {"#22A35C", "#22A35C"}, // rgb(34, 163, 92)    ORCA color
    {"#1F8EEA", "#2778D2"}, // rgb(31, 142, 234)   ???
    {"#FF6F00", "#FF9A4D"}, // rgb(255, 111, 0)    Secondary color
    {"#D01B1B", "#BB2A3A"}, // rgb(208, 27, 27)    ???
    {"#262E30", "#E9ECEE"}, // rgb(38, 46, 48)     Button text color | Input Text Color
    {"#DFDFDF", "#1D2023"}, // rgb(223, 223, 223)  Button Background color
    {"#D4D4D4", "#2A2E32"}, // rgb(212, 212, 212)  Button Background color on Hover
    {"#6B6A6A", "#A3A9AD"}, // rgb(107, 107, 106)  Button Dimmed text
    {"#2EB869", "#2EB869"}, // rgb(34, 163, 92)    Button Confirm Color hover | ORCA Color Hover
    {"#6B6B6A", "#A3A9AC"}, // rgb(107, 107, 106)  Input box side text
    {"#2C2C2E", "#B4BABC"}, // rgb(44, 44, 46)     ???
    {"#6B6B6B", "#6F767A"}, // rgb(107, 107, 107)  Disabled Text
    {"#ACACAC", "#55595D"}, // rgb(172, 172, 172)  Disabled Text on boxes | Dimmed Elements
    {"#EEEEEE", "#1E2124"}, // rgb(238, 238, 238)  Separator Line | Title Line Color
    {"#E8E8E8", "#1D2024"}, // rgb(232, 232, 232)  ???
    {"#323A3D", "#E5E7E8"}, // rgb(50, 58, 61)     Softer text color
    {"#FFFFFF", "#0B0C0D"}, // rgb(255, 255, 255)  Window background
    {"#F8F8F8", "#121416"}, // rgb(248, 248, 248)  Sidebar > Titlebar > Gradient Top | BBL monitor page titlebar bg
    {"#F1F1F1", "#111315"}, // rgb(241, 241, 241)  Sidebar > Titlebar > Gradient Bottom
    {"#3B4446", "#050607"}, // rgb(59, 68, 78)     Top Bar / Main tab bar bg color
    {"#CECECE", "#2C3033"}, // rgb(206, 206, 206)  Sidebar wxPanel bg | 
    {"#DBFDD5", "#14241D"}, // rgb(219, 253, 213)  Not Used anymore // Was used for BBS combo boxes etc
    {"#000000", "#FFFFFE"}, // rgb(0, 0, 0)        Mostly Text color wxBlack
    {"#F4F4F4", "#121417"}, // rgb(244, 244, 244)  ???
    {"#DBDBDB", "#2C3034"}, // rgb(219, 219, 219)  Input/Combo Box Border Color
    {"#EDFAF2", "#12251D"}, // rgb(229, 240, 238)  Not Used anymore // Was used for BBS Combo / Dropdown focused background color
    {"#323A3C", "#E5E5E6"}, // rgb(50, 58, 60)     Text color used on search list | 
    {"#303A3C", "#E5E5E5"}, // rgb(48, 58, 60)     Object Table > Column header text color | StaticBox Border Color
    {"#FEFFFF", "#08090A"}, // rgb(254, 255, 255)  Side Tabbar bg | 
    {"#A6A9AA", "#1A1C1E"}, // rgb(166, 169, 170)  Seperator color
    {"#363636", "#B4BABD"}, // rgb(54, 54, 54)     Sidebar > Parameter Label/Title color | Sidebar tab text | Create Filament window text
    {"#F0F0F1", "#15171A"}, // rgb(240, 240, 241)  Disabled element background // ORCA Used better background color for dark mode
    {"#9E9E9E", "#3A3E42"}, // rgb(158, 158, 158)  ???
    {"#D7E8DE", "#14241C"}, // rgb(215, 232, 222)  Not Used anymore // Leftover from BBS
    {"#2B3436", "#808080"}, // rgb(43, 52, 54)     Not Used anymore // Leftover from BBS. Was used as main fill color of icons
    {"#ABABAB", "#ABABAB"},
    {"#D9D9D9", "#1A1C1F"}, // rgb(217, 217, 217)  Sidebar > Toggle button track color
    {"#FFFEFE", "#D8D9D9"}, // rgb(255, 254, 254)  Sidebar > Toggle button thumb color
    {"#EBF9F0", "#17382A"},
    //{"#F0F0F0", "#4C4C54"},
    // ORCA
    {"#BFE1DE", "#17382B"}, // rgb(191, 225, 222)  Dropdown checked item background color > ORCA color with %25 opacity
    {"#E5F0EE", "#12251C"}, // rgb(229, 240, 238)  Combo / Dropdown focused background color > ORCA color with %10 opacity
};

std::tuple<double, double, double> StateColor::GetLAB(const wxColour& color) {
    // Convert color to RGB color space
    double r = color.Red() / 255.0;
    double g = color.Green() / 255.0;
    double b = color.Blue() / 255.0;

    // Convert to XYZ color space
    double x = 0.412453*r + 0.357580*g + 0.180423*b;
    double y = 0.212671*r + 0.715160*g + 0.072169*b;
    double z = 0.019334*r + 0.119193*g + 0.950227*b;

    // Normalize XYZ values
    double x_n = x / 0.950456;
    double y_n = y / 1.0;
    double z_n = z / 1.088754;

    // Convert to LAB color space
    double epsilon = 0.008856;
    double kappa = 903.3;
    double fx = (x_n > epsilon) ? cbrt(x_n) : (kappa*x_n + 16.0) / 116.0;
    double fy = (y_n > epsilon) ? cbrt(y_n) : (kappa*y_n + 16.0) / 116.0;
    double fz = (z_n > epsilon) ? cbrt(z_n) : (kappa*z_n + 16.0) / 116.0;

    double l = 116.0 * fy - 16.0;
    double a = 500.0 * (fx - fy);
    double b_lab = 200.0 * (fy - fz);

    return std::tuple<double, double, double>(l, a, b_lab);
}

double StateColor::LAB_Delta_E(const wxColour& color1, const wxColour& color2) {
    auto [l1, a1, b1] = GetLAB(color1);
    auto [l2, a2, b2] = GetLAB(color2);
    return sqrt((l1 - l2) * (l1 - l2) + (a1 - a2) * (a1 - a2) + (b1 - b2) * (b1 - b2));
}

double StateColor::GetColorDifference(const wxColour& color1, const wxColour& color2) {
    return LAB_Delta_E(color1, color2);
}

double StateColor::GetLightness(const wxColour& color) {
    auto [l, a, b_lab] = GetLAB(color);
    return l;
}

// Function to lighten or darken a wxColour using LAB color space
wxColour StateColor::SetLightness(const wxColour& color, double lightness) {
    auto [l, a, b_lab] = GetLAB(color);

    // Clamp lightness value
    l = std::max(0.0, std::min(100.0, lightness));

    // Convert back to XYZ color space
    double fy_3 = (l + 16.0) / 116.0;
    double fx_3 = a / 500.0 + fy_3;
    double fz_3 = fy_3 - b_lab / 200.0;

    double epsilon = 0.008856;
    double kappa = 903.3;
    double x_3 = (fx_3 > epsilon) ? fx_3 * fx_3 * fx_3 : (116.0 * fx_3 - 16.0) / kappa;
    double y_3 = (l > kappa*epsilon) ? fy_3 * fy_3 * fy_3 : l / kappa;
    double z_3 = (fz_3 > epsilon) ? fz_3 * fz_3 * fz_3 : (116.0 * fz_3 - 16.0) / kappa;

    // Denormalize XYZ values
    double x = x_3 * 0.950456;
    double y = y_3 * 1.0;
    double z = z_3 * 1.088754;

    // Convert XYZ to RGB
    double r_new = 3.240479*x - 1.537150*y - 0.498535*z;
    double g_new = -0.969256*x + 1.875992*y + 0.041556*z;
    double b_new = 0.055648*x - 0.204043*y + 1.057311*z;

    // Clamp RGB values
    r_new = std::max(0.0, std::min(1.0, r_new));
    g_new = std::max(0.0, std::min(1.0, g_new));
    b_new = std::max(0.0, std::min(1.0, b_new));

    // Convert back to wxColour
    int r_int = static_cast<int>(r_new * 255);
    int g_int = static_cast<int>(g_new * 255);
    int b_int = static_cast<int>(b_new * 255);

    return wxColour(r_int, g_int, b_int);
}

wxColour StateColor::LightenDarkenColor(const wxColour& color, int amount) {
    auto [l, a, b_lab] = GetLAB(color);

    // Modify lightness
    l += amount;

    // Clamp lightness value
    l = std::max(0.0, std::min(100.0, l));

    // Convert back to XYZ color space
    double fy_3 = (l + 16.0) / 116.0;
    double fx_3 = a / 500.0 + fy_3;
    double fz_3 = fy_3 - b_lab / 200.0;

    double epsilon = 0.008856;
    double kappa = 903.3;
    double x_3 = (fx_3 > epsilon) ? fx_3 * fx_3 * fx_3 : (116.0 * fx_3 - 16.0) / kappa;
    double y_3 = (l > kappa*epsilon) ? fy_3 * fy_3 * fy_3 : l / kappa;
    double z_3 = (fz_3 > epsilon) ? fz_3 * fz_3 * fz_3 : (116.0 * fz_3 - 16.0) / kappa;

    // Denormalize XYZ values
    double x = x_3 * 0.950456;
    double y = y_3 * 1.0;
    double z = z_3 * 1.088754;

    // Convert XYZ to RGB
    double r_new = 3.240479*x - 1.537150*y - 0.498535*z;
    double g_new = -0.969256*x + 1.875992*y + 0.041556*z;
    double b_new = 0.055648*x - 0.204043*y + 1.057311*z;

    // Clamp RGB values
    r_new = std::max(0.0, std::min(1.0, r_new));
    g_new = std::max(0.0, std::min(1.0, g_new));
    b_new = std::max(0.0, std::min(1.0, b_new));

    // Convert back to wxColour
    int r_int = static_cast<int>(r_new * 255);
    int g_int = static_cast<int>(g_new * 255);
    int b_int = static_cast<int>(b_new * 255);

    return wxColour(r_int, g_int, b_int);
}

std::map<wxColour, wxColour> const & StateColor::GetDarkMap()
{
    return gDarkColors;
}

void StateColor::SetDarkMode(bool dark) { gDarkMode = dark; }

// printed: its own colours, written in the code as they are in dark, and what each is in light.
static std::map<wxColour, wxColour> gPrintedLight{
    {wxColour(5, 6, 7), wxColour(227, 226, 231)},        // the top bar; the top of every page
    {wxColour(59, 68, 70), wxColour(227, 226, 231)},     // #3B4446, the engine's own name for the same
    {wxColour(16, 17, 18), wxColour(240, 239, 243)},     // the pill round the tabs
    {wxColour(30, 31, 32), wxColour(210, 209, 216)},
    {wxColour(26, 27, 28), wxColour(249, 248, 251)},     // a tab under the pointer
    {wxColour(50, 52, 54), wxColour(255, 255, 255)},     // the chosen tab
    {wxColour(82, 84, 87), wxColour(180, 179, 186)},
    {wxColour(244, 245, 245), wxColour(21, 23, 26)},     // words
    {wxColour(163, 169, 173), wxColour(74, 79, 85)},
    {wxColour(22, 23, 24), wxColour(243, 242, 246)},     // the gear
    {wxColour(40, 41, 42), wxColour(201, 200, 207)},
    {wxColour(18, 19, 20), wxColour(220, 219, 224)},     // Slice and its arrow: cannot be pressed, pressed, under the pointer, plain
    {wxColour(44, 46, 48), wxColour(233, 232, 236)},
    {wxColour(38, 40, 42), wxColour(255, 255, 255)},
    {wxColour(25, 26, 27), wxColour(244, 243, 246)},
    {wxColour(30, 32, 34), wxColour(207, 206, 212)},
    {wxColour(72, 76, 80), wxColour(165, 164, 172)},
    {wxColour(48, 50, 53), wxColour(191, 190, 197)},
    {wxColour(104, 108, 112), wxColour(140, 142, 148)},
    {wxColour(232, 234, 236), wxColour(21, 23, 26)},
    {wxColour(44, 46, 49), wxColour(255, 255, 255)},     // the main gray button: plain, under the pointer, pressed, its edge
    {wxColour(56, 58, 61), wxColour(248, 247, 250)},
    {wxColour(60, 63, 66), wxColour(237, 236, 240)},
    {wxColour(98, 102, 106), wxColour(143, 142, 150)},
    {wxColour(44, 48, 51), wxColour(244, 243, 246)},     // Back to Simple
    {wxColour(30, 33, 35), wxColour(255, 255, 255)},
};

inline wxColour darkModeColorFor2(wxColour const &color)
{
    if (!gDarkMode) {
        const auto light = gPrintedLight.find(color);
        return light != gPrintedLight.end() ? light->second : color;
    }
    auto iter = gDarkColors.find(color);
    if (iter != gDarkColors.end()) return iter->second;
    return color;
}

std::map<wxColour, wxColour> revert(std::map<wxColour, wxColour> const & map)
{
    std::map<wxColour, wxColour> map2;
    for (auto &p : map) map2.emplace(p.second, p.first);
    return map2;
}

wxColour StateColor::lightModeColorFor(wxColour const &color)
{
    static std::map<wxColour, wxColour> gLightColors = revert(gDarkColors);
    auto iter = gLightColors.find(color);
    if (iter != gLightColors.end()) return iter->second;
    return color;
}

wxColour StateColor::darkModeColorFor(wxColour const &color) { return darkModeColorFor2(color); }

StateColor::StateColor(wxColour const &color) { append(color, 0); }

StateColor::StateColor(wxString const &color) { append(color, 0); }

StateColor::StateColor(unsigned long color) { append(color, 0); }

void StateColor::append(wxColour const & color, int states)
{
    statesList_.push_back(states);
    colors_.push_back(color);
}

void StateColor::append(wxString const & color, int states)
{
    wxColour c1(color);
    append(c1, states);
}

void StateColor::append(unsigned long color, int states)
{
    if ((color & 0xff000000) == 0)
        color |= 0xff000000;
    wxColour cl; cl.SetRGBA((color & 0xff00ff00) | ((color & 0xff) << 16) | ((color >> 16) & 0xff));
    append(cl, states);
}

void StateColor::clear()
{
    statesList_.clear();
    colors_.clear();
}

int StateColor::states() const
{
    int states = 0;
    for (auto s : statesList_) states |= s;
    states = (states & 0xffff) | (states >> 16);
    if (takeFocusedAsHovered_ && (states & Hovered))
        states |= Focused;
    return states;
}

wxColour StateColor::defaultColor() {
    return colorForStates(0);
}

wxColour StateColor::colorForStates(int states)
{
    bool focused = takeFocusedAsHovered_ && (states & Focused);
    for (int i = 0; i < statesList_.size(); ++i) {
        int s = statesList_[i];
        int on = s & 0xffff;
        int off = s >> 16;
        if ((on & states) == on && (off & ~states) == off) {
            return darkModeColorFor2(colors_[i]);
        }
        if (focused && (on & Hovered)) {
            on |= Focused;
            on &= ~Hovered;
            if ((on & states) == on && (off & ~states) == off) {
                return darkModeColorFor2(colors_[i]);
            }
        }
    }
    return wxColour(0, 0, 0, 0);
}

wxColour StateColor::colorForStatesNoDark(int states)
{
    bool focused = takeFocusedAsHovered_ && (states & Focused);
    for (int i = 0; i < statesList_.size(); ++i) {
        int s = statesList_[i];
        int on = s & 0xffff;
        int off = s >> 16;
        if ((on & states) == on && (off & ~states) == off) {
            return colors_[i];
        }
        if (focused && (on & Hovered)) {
            on |= Focused;
            on &= ~Hovered;
            if ((on & states) == on && (off & ~states) == off) {
                return colors_[i];
            }
        }
    }
    return wxColour(0, 0, 0, 0);
}

int StateColor::colorIndexForStates(int states)
{
    for (int i = 0; i < statesList_.size(); ++i) {
        int s   = statesList_[i];
        int on  = s & 0xffff;
        int off = s >> 16;
        if ((on & states) == on && (off & ~states) == off) { return i; }
    }
    return -1;
}

bool StateColor::setColorForStates(wxColour const &color, int states)
{
    for (int i = 0; i < statesList_.size(); ++i) {
        if (statesList_[i] == states) {
            colors_[i] = color;
            return true;
        }
    }
    return false;
}

void StateColor::setTakeFocusedAsHovered(bool set) { takeFocusedAsHovered_ = set; }
