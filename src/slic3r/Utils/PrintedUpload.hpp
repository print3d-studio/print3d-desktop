#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// Said when the connection broke off twice while a file was being sent, on any printer.
inline constexpr const char* printed_upload_dropped =
    "The connection to the printer dropped while the file was being sent. Check that the printer is on and close enough to your Wi-Fi, then try again.";

// Copies one sliced file onto a printer's own storage: FTP over TLS on port 990 (TLS from the
// first byte), user "bblp" with the access code, the same way the phone app does it
// (Upload.swift). The printer insists that the data connection continues the TLS session of
// the control connection; libcurl does that by itself.
//
// The printer signs its own certificate, so it is checked against the pin PrintedLink
// remembered: a printer showing a different certificate is refused.
//
// The copy runs on its own thread. Both callbacks are called on that thread.
class PrintedUpload
{
public:
    // A copy whose connection drops starts over once by itself, which is told as progress(0, 0).
    using Progress = std::function<void(std::uint64_t sent, std::uint64_t total)>;
    using Done     = std::function<void(bool ok, const std::string& error)>;

    // `remote` is a plain file name, kept in the top folder of the printer's storage.
    static std::shared_ptr<PrintedUpload> start(const std::string& host,
                                                const std::string& code,
                                                const std::string& pin,
                                                const std::string& local_path,
                                                const std::string& remote,
                                                Progress           progress,
                                                Done               done);

    // Stops the copy. `done` is still called, with ok == false and an empty error.
    void cancel();

    PrintedUpload(const PrintedUpload&) = delete;
    PrintedUpload& operator=(const PrintedUpload&) = delete;
    ~PrintedUpload();

private:
    PrintedUpload();
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
