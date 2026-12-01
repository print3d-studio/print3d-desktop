#pragma once

#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// The listening half of printed's local API: a small HTTP server that answers only on this
// computer (127.0.0.1) and only requests carrying the key it was started with. What the
// requests do is up to the handler (PrintedApi).
//
// Requests are handled on the server's own threads, several at once.
class PrintedApiServer
{
public:
    struct Answer
    {
        int         status{200};
        std::string body; // JSON text
    };
    using Handler = std::function<Answer(const std::string& method, const std::string& path, const std::string& body)>;

    PrintedApiServer();
    ~PrintedApiServer();
    PrintedApiServer(const PrintedApiServer&) = delete;
    PrintedApiServer& operator=(const PrintedApiServer&) = delete;

    // Starts listening on the first free port from `first_port` up (ten tries). Returns the
    // port, or 0 when none could be opened.
    int  start(int first_port, const std::string& token, Handler handler);
    void stop();

    // A fresh random key, 64 hex characters.
    static std::string new_token();

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
