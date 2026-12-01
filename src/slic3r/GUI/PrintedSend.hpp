#pragma once

#include <nlohmann/json.hpp>

namespace Slic3r {
namespace GUI {

class Plater;

// What is on the current plate, in the words printed's pages and its API use: the project's
// name, the plate's number, the printer and build plate it is set up for, whether it is
// sliced, and if so the time, grams and filaments. Call on the GUI thread.
nlohmann::json printed_plate_json(Plater* plater);

// printed's Send To Printer: packs the sliced plate, then opens a window that shows what
// will be printed, on which printer, on which build plate, with which spools. Nothing leaves
// this computer until the user presses Send And Print in that window. With no printer set
// up yet it opens the Printer tab, where one is added.
void printed_send_plate(Plater* plater, int plate_idx);

} // namespace GUI
} // namespace Slic3r
