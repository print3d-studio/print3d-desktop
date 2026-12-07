#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Slic3r {

// What latest.json says about the newest printed (the file is made by printed-mac-release.sh):
//   {"version": "0.2.1", "min_version": "0.2.0", "notes": ["one line", ...],
//    "mac": {"url": "https://...dmg", "sha256": "...", "size": 330168948}, "windows": {...}}
// min_version: copies older than it have to update before they can be used.
struct PrintedRelease
{
    std::string              version, url, sha256;
    std::uint64_t            size{0};
    std::vector<std::string> notes;
    bool                     required{false};
    // True when this computer can install it by itself; otherwise the download opens in the browser.
    bool                     installs{false};
};

// Looks for a newer printed, downloads it, checks it and puts it in place of the running one.
// Every function that takes a callback works on a thread of its own, and calls back on that thread.
class PrintedUpdater
{
public:
    // True if version a is later than b ("0.10.0" after "0.9.1").
    static bool later(const std::string& a, const std::string& b);
    // Reads latest.json for this computer. False when it is not one, or names a place printed does not download from.
    static bool parse(const std::string& text, const std::string& mine, PrintedRelease& out);

    // Asks each address in turn until one answers with a proper latest.json. `reached` is false when none did.
    static void look(std::vector<std::string> urls, std::string mine, std::function<void(bool reached, PrintedRelease newest)> done);

    // Downloads and checks `release`, and lays the new app beside the running one. `error` is empty when it is ready.
    // `progress` has the bytes so far; then, with installing true, the unpacking and checking. stop() ends it.
    void fetch(const PrintedRelease& release, const std::string& folder, std::function<void(std::uint64_t done, bool installing)> progress,
               std::function<void(std::string error)> done);
    void stop() { m_stop = true; }

    // The last thing the app does: the new app takes the running one's place, and is opened once this process has
    // ended. Returns false, with nothing changed, if it could not.
    bool swap_and_reopen();

    // What an update that was never finished left beside the app. Not while one is being fetched.
    static void clear_leftovers();

private:
    std::atomic<bool> m_stop{false};
    std::string       m_staged, m_app;
};

} // namespace Slic3r
