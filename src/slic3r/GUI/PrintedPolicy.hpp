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

// printed Pro, the paid plan: connecting an AI (the Claude connection on this computer included) and, once
// the relay exists, remote control and camera from the phone. With the gate on, Connect and the
// local API wait for the plan. There are no accounts or payments yet, so the plan is started
// on this computer with one click and nothing is charged; the relay replaces that step.
inline constexpr bool        printed_paid_gate       = true;
inline constexpr const char* printed_plan_price      = "9.99";
// How many printers a plan may keep: the free plan one, PRINT3D Pro five. (Pro+, not on sale
// yet, will be ten.) Only adding is held to it: printers already saved are never taken away.
inline constexpr int         printed_printers_free   = 1;
inline constexpr int         printed_printers_pro    = 5;
inline constexpr const char* printed_plan_beta_price = "4.99";
// PRINT3D's relay: accounts, sign-in and PRINT3D Pro (the private printed-relay project).
inline constexpr const char* printed_relay_url = "https://printed-relay.print3dstudio.workers.dev";

} // namespace GUI
} // namespace Slic3r
