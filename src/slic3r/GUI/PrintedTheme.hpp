#pragma once

namespace Slic3r {
namespace GUI {

// printed: dark or light, the owner's choice in Settings > General, whatever the computer is set to.
// Dark unless they say otherwise. The choice is kept in the app's settings under printed_theme
// (GUI_App::init_app_config reads it, GUI_App::printed_set_light changes it).
//
// How it reaches everything:
//  - the pages: resources/web/printed/theme.css, every colour under a name with a dark and a light value;
//  - native parts drawn with StateColor: the colours in the code are the dark ones; StateColor.cpp swaps them
//    (gPrintedLight for printed's own, the engine's own table for the rest) as they are drawn;
//  - icons named p3d_...: BitmapCache.cpp swaps their colours;
//  - the 3D view: the engine's own light set.
inline bool printed_light_on = false;

template<class T> inline T printed_pick(const T& dark, const T& light) { return printed_light_on ? light : dark; }

} // namespace GUI
} // namespace Slic3r
