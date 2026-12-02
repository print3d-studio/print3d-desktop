#pragma once

namespace Slic3r {
namespace GUI {

// printed: the strip of tools along the top of the 3D view sits this far below the app's
// top bar instead of touching it. In canvas pixels; `scale` is the canvas's own scale.
inline float printed_toolbar_gap(float scale) { return 12.0f * scale; }

// printed: that strip is one bar the whole width of the view, this far in from each side.
inline float printed_strip_inset(float scale) { return 10.0f * scale; }

// printed: the space kept between the side panel's button and the first tool on that bar.
inline float printed_strip_gap(float scale) { return 16.0f * scale; }

} // namespace GUI
} // namespace Slic3r
