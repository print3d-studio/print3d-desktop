#pragma once

// The PRINT3D mark in the Mac menu bar (Ian, Dec 23): only the P, no text and no background,
// like the system's own items. A click drops down the helper panel (PrintedHelper).
#ifdef __APPLE__

#include <functional>
#include <string>

namespace Slic3r {
namespace GUI {

// Screen rectangle of the menu bar item, in wx coordinates (top-left origin, points).
struct PrintedMenuBarRect
{
    int x{0}, y{0}, w{0}, h{0};
};

// Puts the item in the menu bar; on_click gets where the item is. icon_path: a template PNG drawn @2x.
void printed_menubar_install(const std::string& icon_path, std::function<void(const PrintedMenuBarRect&)> on_click);
void printed_menubar_remove();
// Highlights the item while its panel is open, as the system's own menus do.
void printed_menubar_highlight(bool on);
// Makes a borderless wx window look like a menu bar panel: see-through outside its rounded corners,
// a shadow, above other windows and on every Space. native_view: wxWindow::GetHandle().
void printed_menubar_style_panel(void* native_view, double corner_radius);
// While the panel is open: a click anywhere but the panel or the mark (in PRINT3D or another app) calls
// on_outside. The panel is shown without making PRINT3D the front app, so its main window stays put.
void printed_menubar_watch_outside(void* native_view, std::function<void()> on_outside);
void printed_menubar_unwatch();
// Puts the panel above everything without bringing PRINT3D forward.
void printed_menubar_show_panel(void* native_view);

} // namespace GUI
} // namespace Slic3r

#endif
