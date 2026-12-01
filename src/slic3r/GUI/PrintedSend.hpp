#pragma once

namespace Slic3r {
namespace GUI {

class Plater;

// printed's Send To Printer: packs the sliced plate, then opens a window that shows what
// will be printed, on which printer, with which spools. Nothing leaves this computer until
// the user presses Send And Print in that window. With no printer set up yet it opens the
// Printer tab, where one is added.
void printed_send_plate(Plater* plater, int plate_idx);

} // namespace GUI
} // namespace Slic3r
