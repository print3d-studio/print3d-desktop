#pragma once

// The panel that drops down from the PRINT3D mark in the Mac menu bar (Ian, Dec 23): the printer in use
// at a glance, with Pause, Stop, its light, Live View and Open PRINT3D. It lives as long as the app does.
#include <nlohmann/json.hpp>

namespace Slic3r {
namespace GUI {

// Puts the mark in the menu bar (macOS only; nothing elsewhere yet).
void printed_helper_start();
void printed_helper_stop();
// The panel's page (helper.html) asking for something: {"do": "size" | "close" | "raise", ...}.
void printed_helper_message(const nlohmann::json& data);

} // namespace GUI
} // namespace Slic3r
