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
// Around a change of printer made for the user (the connector): in Auto the answers' edits to
// the quality are dropped first, so the slicer has nothing unsaved to ask about, and laid back
// over the new printer's quality afterwards. Both do nothing in Advanced.
void printed_easy_before_switch();
// keep_quality: the quality was just chosen by name; only strength and supports are laid back.
void printed_easy_after_switch(bool keep_quality = false);

// After a file made for another printer was opened: filaments that came inside the file (with that
// printer's own G-code) are swapped for this printer's plain one of the same material.
void printed_drop_file_filaments();

int printed_easy_spool();
// The spool chosen on the Simple panel belongs to one printer's slots: forgotten when the live printer changes.
void printed_easy_forget_spool();
// True when Simple is on and its speed answer is ASAP: the print then runs at the printer's
// Sport speed.
bool printed_easy_sport();

// Shared with the local API. Each returns an error to show, or an empty string.
std::string printed_set_build_plate(const std::string& wanted);
std::string printed_set_filament(int number, const std::string& preset_name);

} // namespace GUI
} // namespace Slic3r
