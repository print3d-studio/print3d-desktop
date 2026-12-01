#pragma once

#include <string>

namespace Slic3r {

// A picture (JPEG) of printed's own front window as it is on screen now, at one pixel per
// point, so the user's AI can see what the user sees: the plate, the model, a message.
// Only printed's own windows are ever read. Empty when there is none on screen, or on a
// system where this is not built.
std::string printed_window_jpeg();

} // namespace Slic3r
