#pragma once

namespace Slic3r {
namespace GUI {

// printed: the entries that lead to the upstream project's own services are not offered: its
// cloud sign-in and preset sync, its plugin store, its wiki and video links, its network and
// rendering self-tests, and the vendor network plug-in. printed talks to printers itself and
// has no pages of its own for these yet. The code stays; only the doors are closed.
inline constexpr bool printed_upstream_extras = false;

} // namespace GUI
} // namespace Slic3r
