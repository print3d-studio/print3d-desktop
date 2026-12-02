#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace Slic3r {
namespace GUI {

// Prepare's Easy mode: the beginner's panel (resources/web/printed/easy.html) in place of the
// slicer's own sidebar. It asks what the print is for in plain words and turns the answers
// into the slicer's settings; Expert puts the full sidebar back. Everything here runs on the
// GUI thread.

// True when Prepare shows the Easy panel (the default).
bool printed_easy_on();
void printed_set_easy(bool on);

// One message from the Easy panel: {get: true}, or {set: "plate" | "look" | "speed" |
// "strong" | "supports" | "spool" | "mode", value}. Each one is answered with the panel's state.
void printed_easy_message(const nlohmann::json& data);

// The spool picked on the Easy panel (0 = A1), or -1 when none has been picked.
int printed_easy_spool();

// Shared with the local API. Each returns an error to show, or an empty string.
std::string printed_set_build_plate(const std::string& wanted);
std::string printed_set_filament(int number, const std::string& preset_name);

} // namespace GUI
} // namespace Slic3r
