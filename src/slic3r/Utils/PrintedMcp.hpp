#pragma once

namespace Slic3r {

// printed's connector for AI apps: `printed --printed-mcp`. The AI app (Claude Desktop
// first) starts this as a small helper and talks to it over stdin/stdout in the Model
// Context Protocol. The helper itself does nothing to a printer: it passes each request
// to the running printed app over printed's local API (PrintedApi), which answers only
// on this computer and only with the key printed wrote for it.
//
// It starts none of the app (no window, no settings, no slicer) and returns when the AI
// app closes its end.
int printed_mcp_main();

} // namespace Slic3r
