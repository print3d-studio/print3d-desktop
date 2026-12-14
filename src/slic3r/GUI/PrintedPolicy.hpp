#pragma once

namespace Slic3r {
namespace GUI {

// printed: the entries that lead to the upstream project's own services are not offered: its
// cloud sign-in and preset sync, its plugin store, its wiki and video links, its network and
// rendering self-tests, and the vendor network plug-in. printed talks to printers itself and
// has no pages of its own for these yet. The code stays; only the doors are closed.
inline constexpr bool printed_upstream_extras = false;

// printed: Orca's old-style question windows (wxWidgets dialogs that ask during an ordinary step) are not shown; the
// choice a beginner would make is taken instead (Ian: no old-style pop-ups anywhere in PRINT3D).
inline constexpr bool printed_no_old_dialogs = true;

// printed's own version (the engine underneath keeps upstream's numbering), and where the app
// asks whether a newer one is out: latest.json (PrintedUpdater.hpp), on printed's site or, if it is
// not there, with the newest release on GitHub. Nothing about the user or the computer is sent.
// EVERY release needs a higher number here: copies already out compare theirs with it.
inline constexpr const char* printed_version      = "0.2.5";
// The date of the Terms and Privacy Policy people agree to. A later date makes everybody agree again, once. Change it only
// together with the published pages and the phone app's (Agreement.terms in DashboardPage.swift, web/legal).
inline constexpr const char* printed_terms        = "2026-12-08";
inline constexpr const char* printed_update_url   = "https://print3d.studio/desktop/latest.json";
inline constexpr const char* printed_update_url_2 = "https://github.com/print3d-studio/print3d-desktop/releases/latest/download/latest.json";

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
inline constexpr const char* printed_relay_url = "https://connect.print3d.studio";

} // namespace GUI
} // namespace Slic3r
