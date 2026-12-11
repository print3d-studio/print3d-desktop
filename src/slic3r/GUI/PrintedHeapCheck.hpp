#pragma once

// printed: TEMPORARY (Dec 10, Windows): finds where in the start the heap first breaks. Each call checks every heap of
// the process and writes one line the first time it finds one broken. Remove once the cause is found.
#include <string>

namespace Slic3r {
void printed_heap_check(const char* where);
} // namespace Slic3r
