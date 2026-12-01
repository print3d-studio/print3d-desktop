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

    // A long answer sent in pieces (the camera's video for the pages): called with the request's
    // path and a function that sends one piece and says whether the other end is still there.
    // The pages cannot send the key in a header, so a stream has its own key in the address
    // ("?k=...") and can only be read, never asked to do anything.
    using Writer = std::function<bool(const std::string& piece)>;
    using Stream = std::function<void(const std::string& path, const Writer& write)>;
    void set_stream(const std::string& path, const std::string& key, const std::string& content_type, Stream stream);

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
    std::string           m_stream_path, m_stream_key, m_stream_type;
    Stream                m_stream;
};

} // namespace Slic3r
