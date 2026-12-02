#pragma once

namespace Slic3r {
namespace GUI {

// printed: the entries that lead to the upstream project's own services are not offered: its
// cloud sign-in and preset sync, its plugin store, its wiki and video links, its network and
// rendering self-tests, and the vendor network plug-in. printed talks to printers itself and
// has no pages of its own for these yet. The code stays; only the doors are closed.
inline constexpr bool printed_upstream_extras = false;

// printed's own version (the engine underneath keeps upstream's numbering), and where the app
// asks whether a newer one is out: a small JSON file on printed's site,
//   {"version": "0.2.0", "url": "https://print3d.studio/...", "notes": "one line"}
// Nothing about the user or the computer is sent with the request.
inline constexpr const char* printed_version    = "0.1.0";
inline constexpr const char* printed_update_url = "https://print3d.studio/desktop/latest.json";

} // namespace GUI
} // namespace Slic3r
