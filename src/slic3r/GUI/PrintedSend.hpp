#pragma once

#include <boost/filesystem/path.hpp>
#include <nlohmann/json.hpp>
#include <string>

namespace Slic3r {
namespace GUI {

class Plater;

// What is on the current plate, in the words printed's pages and its API use: the project's
// name, the plate's number, the printer and build plate it is set up for, whether it is
// sliced, and if so the time, grams and filaments. Call on the GUI thread.
nlohmann::json printed_plate_json(Plater* plater);

// A model put on an Untitled plate names the project after its file, as opening one from the
// menu does, so the window and a later save use the same name the plate goes by. GUI thread.
void printed_name_untitled_project(Plater* plater, const boost::filesystem::path& file);

// The plate PRINT3D closed with comes back at the next start: its models where they stood, and
// the project's name (the settings are kept anyway). Keep with nullptr to forget it. GUI thread.
void printed_keep_last_plate(Plater* plater);
bool printed_restore_last_plate(Plater* plater);

// An already sliced file is open and it was sliced for another model than the user's printer. It can be looked at but not
// printed. Read from the file itself, so it stays right whatever Prepare is set to. Call on the GUI thread.
bool printed_wrong_printer(Plater* plater);

// printed's Send To Printer: packs the sliced plate, then opens a window that shows what
// will be printed, on which printer, on which build plate, with which spools. Nothing leaves
// this computer until the user presses Send And Print in that window. With no printer set
// up yet it opens the Printer tab, where one is added.
void printed_send_plate(Plater* plater, int plate_idx);

// Print History's Print Again: the same window, for a print sent before. path is the sliced
// file Print History kept for it; anything else is refused.
void printed_send_again(const std::string& path);

} // namespace GUI
} // namespace Slic3r
