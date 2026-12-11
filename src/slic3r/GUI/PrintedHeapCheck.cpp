#include "PrintedHeapCheck.hpp"

#include <boost/log/trivial.hpp>

#ifdef _WIN32
#include <windows.h>
#include <atomic>
#include <vector>
#endif

namespace Slic3r {

void printed_heap_check(const char* where)
{
#ifdef _WIN32
    static std::atomic<bool> reported{false};
    if (reported.load())
        return;
    std::vector<HANDLE> heaps(64);
    DWORD               n = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
    if (n > heaps.size()) {
        heaps.resize(n);
        n = GetProcessHeaps(n, heaps.data());
    }
    for (DWORD i = 0; i < n && i < heaps.size(); ++i)
        if (!HeapValidate(heaps[i], 0, nullptr)) {
            if (!reported.exchange(true))
                BOOST_LOG_TRIVIAL(fatal) << "printed heap: broken at " << where << " (heap " << i << " of " << n << ")";
            return;
        }
    BOOST_LOG_TRIVIAL(info) << "printed heap: fine at " << where;
#else
    (void) where;
#endif
}

} // namespace Slic3r
