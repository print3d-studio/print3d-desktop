#pragma once

#include <string>

namespace Slic3r {

// A picture (JPEG) of printed's own front window as it is on screen now, at one pixel per
// point, so the user's AI can see what the user sees: the plate, the model, a message.
// Only printed's own windows are ever read. Empty when there is none on screen, or on a
// system where this is not built.
// main_window: the main frame's NSWindow (wxWindow::MacGetTopLevelWindowRef), or null. Used when
// no window of printed is on screen (another desktop, or behind a full-screen app).
std::string printed_window_jpeg(void* main_window = nullptr);

} // namespace Slic3r
