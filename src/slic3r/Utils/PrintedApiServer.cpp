#include "PrintedApiServer.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/socket_base.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/system/error_code.hpp>

#include <atomic>
#include <cstdio>
#include <exception>
#include <random>
#include <thread>
#include <utility>

namespace Slic3r {

namespace asio  = boost::asio;
namespace beast = boost::beast;
namespace http  = beast::http;
using tcp       = asio::ip::tcp;

struct PrintedApiServer::Impl : std::enable_shared_from_this<PrintedApiServer::Impl>
{
    asio::io_context  io;
    tcp::acceptor     acceptor{io};
    std::string       token;
    Handler           handler;
    std::atomic<bool> running{false};

    void accept_loop();
    void serve(tcp::socket socket);
};

void PrintedApiServer::Impl::accept_loop()
{
    while (running.load()) {
        boost::system::error_code ec;
        tcp::socket               socket(io);
        acceptor.accept(socket, ec);
        if (ec) {
            if (!running.load())
                break;
            continue;
        }
        std::thread([self = shared_from_this(), s = std::move(socket)]() mutable { self->serve(std::move(s)); }).detach();
    }
}

void PrintedApiServer::Impl::serve(tcp::socket socket)
{
    try {
        beast::flat_buffer                      buffer;
        http::request_parser<http::string_body> parser;
        parser.body_limit(1024 * 1024);
        boost::system::error_code ec;
        http::read(socket, buffer, parser, ec);
        if (ec)
            return;
        const auto& req = parser.get();

        Answer answer;
        // A web page in a browser always names where it came from; the connector never does.
        const bool        from_browser = req.find(http::field::origin) != req.end();
        const std::string given        = std::string(req[http::field::authorization]);
        if (from_browser || given != "Bearer " + token) {
            answer.status = 401;
            answer.body   = "{\"error\":\"This request did not carry printed's key.\"}";
        } else {
            std::string path = std::string(req.target());
            if (const size_t q = path.find('?'); q != std::string::npos)
                path.erase(q);
            try {
                answer = handler(std::string(req.method_string()), path, req.body());
            } catch (const std::exception& e) {
                answer.status = 500;
                answer.body   = "{\"error\":\"printed could not do that.\"}";
            }
        }

        http::response<http::string_body> res(static_cast<http::status>(answer.status), 11);
        res.set(http::field::content_type, "application/json");
        res.set(http::field::connection, "close");
        res.body() = std::move(answer.body);
        res.prepare_payload();
        http::write(socket, res, ec);
        socket.shutdown(tcp::socket::shutdown_both, ec);
    } catch (const std::exception&) {
        // a broken connection: nothing to answer
    }
}

PrintedApiServer::PrintedApiServer() = default;
PrintedApiServer::~PrintedApiServer() { stop(); }

int PrintedApiServer::start(int first_port, const std::string& token, Handler handler)
{
    stop();
    auto impl     = std::make_shared<Impl>();
    impl->token   = token;
    impl->handler = std::move(handler);
    int port      = 0;
    for (int p = first_port; p < first_port + 10 && port == 0; ++p) {
        boost::system::error_code ec;
        const tcp::endpoint       where(asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(p));
        impl->acceptor.open(where.protocol(), ec);
        if (ec)
            return 0;
        impl->acceptor.bind(where, ec);
        if (!ec)
            impl->acceptor.listen(asio::socket_base::max_listen_connections, ec);
        if (ec) {
            boost::system::error_code ignored;
            impl->acceptor.close(ignored);
            continue;
        }
        port = p;
    }
    if (port == 0)
        return 0;
    impl->running.store(true);
    m_impl = impl;
    std::thread([impl] { impl->accept_loop(); }).detach();
    return port;
}

void PrintedApiServer::stop()
{
    if (!m_impl)
        return;
    m_impl->running.store(false);
    boost::system::error_code ec;
    m_impl->acceptor.close(ec);
    m_impl.reset();
}

std::string PrintedApiServer::new_token()
{
    std::random_device rd;
    std::string        out;
    char               buf[9];
    for (int i = 0; i < 8; ++i) {
        std::snprintf(buf, sizeof(buf), "%08x", static_cast<unsigned int>(rd()));
        out += buf;
    }
    return out;
}

} // namespace Slic3r
