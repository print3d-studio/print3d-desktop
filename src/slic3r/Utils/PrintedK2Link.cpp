#include "PrintedK2Link.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/empty_body.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/string_body.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/websocket/stream.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <functional>
#include <string>
#include <thread>
#include <utility>

namespace Slic3r {

namespace asio  = boost::asio;
namespace beast = boost::beast;
namespace http  = beast::http;
using tcp       = asio::ip::tcp;
using json      = nlohmann::json;

namespace {

const char* const ASK_BOXES = "{\"method\":\"get\",\"params\":{\"boxsInfo\":1}}";
// Moonraker's objects that hubcore.js reads (k2Report).
const char* const MOON_QUERY = "/printer/objects/query?print_stats&display_status&extruder&heater_bed"
                               "&temperature_sensor%20chamber_temp&output_pin%20LED&gcode_move&gcode_macro%20Qmode"
                               "&toolhead=homed_axes,position,axis_minimum,axis_maximum";
// What the websocket sends that is about the network or the owner, never passed on.
bool private_key(const std::string& k)
{
    static const char* const KEYS[] = {"sn", "mac", "ip", "ssid", "hostname", "deviceName", "model", "wifiName"};
    return std::any_of(std::begin(KEYS), std::end(KEYS), [&](const char* x) { return k == x; });
}

} // namespace

class PrintedK2Link::Impl : public std::enable_shared_from_this<PrintedK2Link::Impl>
{
public:
    explicit Impl(Callbacks callbacks)
        : m_callbacks(std::move(callbacks)), m_work(asio::make_work_guard(m_io)), m_retry(m_io), m_deadline(m_io), m_tick(m_io)
    {}

    void run() { m_io.run(); }
    void quit()
    {
        asio::post(m_io, [self = shared_from_this()] {
            self->m_wanted = false;
            self->close();
            self->m_work.reset();
        });
    }

    void start(std::string host, bool usr_data, bool self_test)
    {
        asio::post(m_io, [self = shared_from_this(), host = std::move(host), usr_data, self_test]() mutable {
            self->m_host      = std::move(host);
            self->m_usr_data  = usr_data;
            self->m_self_test = self_test;
            self->m_wanted  = true;
            self->m_attempt = 0;
            self->m_serial.clear(); // said again, so the owner knows who is at this address
            self->m_ws_seen = self->m_moon = self->m_boxes = json::object();
            self->open();
        });
    }

    // One command from the pages, already checked there (hubcore.js, k2Command): Klipper G-code,
    // run through Moonraker. Anything else is dropped.
    void send(std::string text)
    {
        asio::post(m_io, [self = shared_from_this(), text = std::move(text)] {
            if (self->m_state != State::Connected)
                return;
            const json j = json::parse(text, nullptr, false);
            if (!j.is_object() || !j.contains("k2") || !j["k2"].is_object())
                return;
            // Start a file already on the printer, the way Creality Print does (CrealityPrint.cpp,
            // start_print_commands): which slot feeds each filament, then the start; no slots named,
            // a plain start from what is loaded.
            if (j["k2"].contains("print") && j["k2"]["print"].is_object()) {
                const json&       pr   = j["k2"]["print"];
                // The page names the file as it lies on a K2; the folder is this model's own.
                std::string       path = pr.value("gcode", std::string());
                const std::string dir  = "/mnt/UDISK/printer_data/gcodes/";
                if (path.size() <= dir.size() || path.compare(0, dir.size(), dir) != 0 || path.find("..") != std::string::npos ||
                    path.find('/', dir.size()) != std::string::npos)
                    return;
                if (self->m_usr_data)
                    path = "/usr/data/printer_data/gcodes/" + path.substr(dir.size());
                json list = json::array();
                if (pr.contains("list") && pr["list"].is_array())
                    for (const json& it : pr["list"])
                        if (it.is_object() && it.value("boxId", -1) == 1 && it.value("materialId", -1) >= 0 && it.value("materialId", -1) <= 3)
                            list.push_back({{"id", it.value("id", std::string())}, {"type", it.value("type", std::string())},
                                            {"color", it.value("color", std::string())}, {"boxId", 1}, {"materialId", it.value("materialId", 0)}});
                if (!list.empty()) {
                    self->write(json{{"method", "set"}, {"params", {{"colorMatch", {{"path", path}, {"list", list}}}}}}.dump());
                    self->write(json{{"method", "set"}, {"params", {{"multiColorPrint", {{"gcode", path}, {"enableSelfTest", 0}}}}}}.dump());
                } else {
                    json params = {{"opGcodeFile", "printprt:" + path}};
                    if (self->m_self_test)
                        params["enableSelfTest"] = 0;
                    self->write(json{{"method", "set"}, {"params", params}}.dump());
                }
                return;
            }
            // A setting on Creality's own socket, the way its app sends it: only these few.
            if (j["k2"].contains("set") && j["k2"]["set"].is_object() && j["k2"]["set"].size() == 1) {
                const std::string key = j["k2"]["set"].begin().key();
                if (key == "pause" || key == "stop" || key == "feedInOrOut" || key == "lightSw" || key == "setFeedratePct" || key == "speedMode" || key == "setPosition" || key == "autohome")
                    self->write(json{{"method", "set"}, {"params", j["k2"]["set"]}}.dump());
                return;
            }
            if (!j["k2"].contains("gcode") || !j["k2"]["gcode"].is_string())
                return;
            const std::string gcode = j["k2"]["gcode"].get<std::string>();
            if (gcode.empty() || gcode.size() > 400)
                return;
            self->request(http::verb::post, "/printer/gcode/script", json{{"script", gcode}}.dump(), [gcode](bool ok, const std::string&) {
                if (!ok)
                    BOOST_LOG_TRIVIAL(warning) << "printed K2: the printer did not take " << gcode;
            });
        });
    }

    void stop()
    {
        asio::post(m_io, [self = shared_from_this()] {
            self->m_wanted = false;
            self->close();
            self->set(State::Idle, "");
        });
    }

private:
    using WebSocket = beast::websocket::stream<beast::tcp_stream>;

    void set(State s, const std::string& error)
    {
        if (s == m_state && error == m_error)
            return;
        m_state = s;
        m_error = error;
        if (m_callbacks.on_state)
            m_callbacks.on_state(s, error);
    }

    // Every asynchronous step carries the generation it was started in and gives up when
    // the connection has been closed or reopened since.
    void close()
    {
        ++m_generation;
        m_retry.cancel();
        m_deadline.cancel();
        m_tick.cancel();
        if (m_ws) {
            boost::system::error_code ec;
            beast::get_lowest_layer(*m_ws).socket().close(ec);
            m_ws.reset();
        }
        m_out.clear();
        m_writing = m_polling = false;
    }

    void fail(const std::string& message)
    {
        close();
        set(State::Failed, message);
        if (!m_wanted)
            return;
        ++m_attempt;
        const int gen  = m_generation;
        const int wait = std::min(30, 4 * m_attempt);
        m_retry.expires_after(std::chrono::seconds(wait));
        m_retry.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (!ec && self->m_wanted && gen == self->m_generation && self->m_state != State::Connected)
                self->open();
        });
    }

    void open()
    {
        close();
        if (!m_wanted || m_host.empty())
            return;
        set(State::Connecting, "");
        const int gen = m_generation;
        m_ws          = std::make_shared<WebSocket>(m_io);
        auto ws       = m_ws;
        auto resolver = std::make_shared<tcp::resolver>(m_io);
        resolver->async_resolve(m_host, "9999",
            [self = shared_from_this(), gen, ws, resolver](const boost::system::error_code& ec, tcp::resolver::results_type results) {
                if (gen != self->m_generation)
                    return;
                if (ec) {
                    self->fail("Can't find that address. Check the numbers.");
                    return;
                }
                beast::get_lowest_layer(*ws).async_connect(results,
                    [self, gen, ws](const boost::system::error_code& ec, const tcp::endpoint&) {
                        if (gen != self->m_generation)
                            return;
                        if (ec) {
                            self->fail(ec == asio::error::connection_refused ?
                                "The printer refused the connection. Check that this is a Creality printer." :
                                "Can't reach that address. Check the numbers, and that this computer is on the same network as the printer.");
                            return;
                        }
                        ws->async_handshake(self->m_host + ":9999", "/", [self, gen, ws](const boost::system::error_code& ec) {
                            if (gen != self->m_generation)
                                return;
                            if (ec) {
                                self->fail("Can't reach the printer (" + ec.message() + ").");
                                return;
                            }
                            self->m_attempt  = 0;
                            // This computer's own address on the printer's network: the camera page needs it.
                            boost::system::error_code lec;
                            const auto here = beast::get_lowest_layer(*ws).socket().local_endpoint(lec);
                            self->m_me      = lec ? std::string() : here.address().to_string();
                            self->m_last_in  = std::chrono::steady_clock::now();
                            self->m_ticks    = 0;
                            set_connected(self);
                            self->write(ASK_BOXES);
                            self->read();
                            self->tick();
                        });
                    });
            });

        // Nothing at that address answers within the time limit.
        m_deadline.expires_after(std::chrono::seconds(14));
        m_deadline.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (!ec && gen == self->m_generation && self->m_state == State::Connecting)
                self->fail("Nothing answered at that address. Check the numbers, and that this computer is on the same network as the printer.");
        });
    }

    static void set_connected(const std::shared_ptr<Impl>& self)
    {
        self->m_deadline.cancel();
        self->set(State::Connected, "");
    }

    // ---- the websocket ----

    void write(std::string text)
    {
        if (!m_ws)
            return;
        m_out.push_back(std::move(text));
        if (!m_writing)
            flush();
    }

    void flush()
    {
        if (!m_ws || m_out.empty()) {
            m_writing = false;
            return;
        }
        m_writing     = true;
        const int gen = m_generation;
        auto ws       = m_ws;
        ws->text(true);
        ws->async_write(asio::buffer(m_out.front()), [self = shared_from_this(), gen, ws](const boost::system::error_code& ec, size_t) {
            if (gen != self->m_generation)
                return;
            if (ec) {
                self->fail("The connection to the printer dropped.");
                return;
            }
            self->m_out.pop_front();
            self->flush();
        });
    }

    void read()
    {
        const int gen = m_generation;
        auto ws       = m_ws;
        ws->async_read(m_in, [self = shared_from_this(), gen, ws](const boost::system::error_code& ec, size_t) {
            if (gen != self->m_generation)
                return;
            if (ec) {
                self->fail("The connection to the printer dropped.");
                return;
            }
            const std::string text = beast::buffers_to_string(self->m_in.data());
            self->m_in.consume(self->m_in.size());
            self->m_last_in = std::chrono::steady_clock::now();
            self->take(text);
            self->read();
        });
    }

    // One websocket message: the CFS spools, or some of the printer's state.
    void take(const std::string& text)
    {
        // The printer checks the connection now and then and closes it unless it hears "ok" back.
        if (text.find("heart_beat") != std::string::npos) {
            write("ok");
            return;
        }
        json j = json::parse(text, nullptr, false);
        if (!j.is_object())
            return; // the printer also sends plain "ok" and the like
        if (j.contains("boxsInfo") && j["boxsInfo"].is_object()) {
            json boxes = j["boxsInfo"];
            if (boxes.contains("materialBoxs") && boxes["materialBoxs"].is_array())
                for (json& b : boxes["materialBoxs"])
                    if (b.is_object())
                        b.erase("sn");
            m_boxes = std::move(boxes);
            m_dirty = true;
            return;
        }
        if (j.contains("sn") && j["sn"].is_string() && m_callbacks.on_serial && j["sn"].get<std::string>() != m_serial) {
            m_serial = j["sn"].get<std::string>();
            m_callbacks.on_serial(m_serial);
        }
        for (auto it = j.begin(); it != j.end(); ++it)
            if (!private_key(it.key()))
                m_ws_seen[it.key()] = it.value();
        m_dirty = true;
    }

    // ---- once a second: poll Moonraker, ask for the spools now and then, pass it all on ----

    void tick()
    {
        const int gen = m_generation;
        m_tick.expires_after(std::chrono::seconds(1));
        m_tick.async_wait([self = shared_from_this(), gen](const boost::system::error_code& ec) {
            if (ec || gen != self->m_generation)
                return;
            ++self->m_ticks;
            // The websocket says something at least when asked for the spools: silence means it is gone.
            if (std::chrono::steady_clock::now() - self->m_last_in > std::chrono::seconds(35)) {
                self->fail("The printer stopped answering.");
                return;
            }
            if (self->m_ticks % 10 == 0)
                self->write(ASK_BOXES);
            if (self->m_ticks % 2 == 0 && !self->m_polling)
                self->poll();
            self->report();
            self->tick();
        });
    }

    void report()
    {
        if (!m_dirty || !m_callbacks.on_report)
            return;
        m_dirty = false;
        json out = {{"k2", {{"moon", m_moon}, {"ws", m_ws_seen}, {"boxs", m_boxes}, {"me", m_me}}}};
        m_callbacks.on_report(out.dump());
    }

    void poll()
    {
        m_polling     = true;
        const int gen = m_generation;
        request(http::verb::get, MOON_QUERY, "", [self = shared_from_this(), gen](bool ok, const std::string& body) {
            if (gen != self->m_generation)
                return;
            self->m_polling = false;
            if (!ok)
                return; // Moonraker is optional: the websocket alone still gives temperatures
            json j = json::parse(body, nullptr, false);
            if (j.is_object() && j.contains("result") && j["result"].is_object() && j["result"].contains("status") && j["result"]["status"].is_object()) {
                if (j["result"]["status"] != self->m_moon) {
                    self->m_moon  = j["result"]["status"];
                    self->m_dirty = true;
                }
            }
        });
    }

    // One HTTP request to Moonraker (port 7125) on its own connection. done(ok, body) runs on the link's thread.
    void request(http::verb verb, const std::string& target, const std::string& body, std::function<void(bool, const std::string&)> done)
    {
        struct Call
        {
            beast::tcp_stream                  stream;
            tcp::resolver                      resolver;
            http::request<http::string_body>   req;
            http::response<http::string_body>  res;
            beast::flat_buffer                 buf;
            explicit Call(asio::io_context& io) : stream(io), resolver(io) {}
        };
        auto call = std::make_shared<Call>(m_io);
        call->req.method(verb);
        call->req.target(target);
        call->req.version(11);
        call->req.set(http::field::host, m_host + ":7125");
        call->req.set(http::field::connection, "close");
        if (!body.empty()) {
            call->req.set(http::field::content_type, "application/json");
            call->req.body() = body;
        }
        call->req.prepare_payload();
        call->stream.expires_after(std::chrono::seconds(verb == http::verb::get ? 4 : 20));
        auto finish = [call, done = std::move(done)](bool ok) {
            boost::system::error_code ignored;
            call->stream.socket().close(ignored);
            done(ok && call->res.result() == http::status::ok, call->res.body());
        };
        call->resolver.async_resolve(m_host, "7125", [call, finish](const boost::system::error_code& ec, tcp::resolver::results_type results) {
            if (ec)
                return finish(false);
            call->stream.async_connect(results, [call, finish](const boost::system::error_code& ec, const tcp::endpoint&) {
                if (ec)
                    return finish(false);
                http::async_write(call->stream, call->req, [call, finish](const boost::system::error_code& ec, size_t) {
                    if (ec)
                        return finish(false);
                    http::async_read(call->stream, call->buf, call->res, [finish](const boost::system::error_code& ec, size_t) { finish(!ec); });
                });
            });
        });
    }

    Callbacks                                                  m_callbacks;
    asio::io_context                                           m_io;
    asio::executor_work_guard<asio::io_context::executor_type> m_work;
    asio::steady_timer                                         m_retry, m_deadline, m_tick;
    std::shared_ptr<WebSocket>                                 m_ws;
    beast::flat_buffer                                         m_in;
    std::deque<std::string>                                    m_out;
    bool                                                       m_writing{false}, m_polling{false}, m_dirty{false}, m_wanted{false};

    json        m_ws_seen = json::object(), m_moon = json::object(), m_boxes = json::object();
    std::string m_host, m_serial, m_error, m_me;
    State       m_state{State::Idle};
    bool        m_usr_data{false}, m_self_test{true};
    int         m_attempt{0}, m_generation{0}, m_ticks{0};
    std::chrono::steady_clock::time_point m_last_in;
};

PrintedK2Link::PrintedK2Link(Callbacks callbacks) : m_impl(std::make_shared<Impl>(std::move(callbacks)))
{
    // The thread keeps the implementation alive until its loop has ended.
    std::thread([impl = m_impl] {
        try {
            impl->run();
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "printed K2 link thread stopped: " << e.what();
        }
    }).detach();
}

PrintedK2Link::~PrintedK2Link() { m_impl->quit(); }

void PrintedK2Link::start(const std::string& host, bool usr_data, bool self_test) { m_impl->start(host, usr_data, self_test); }

void PrintedK2Link::stop() { m_impl->stop(); }

void PrintedK2Link::send(const std::string& json) { m_impl->send(json); }

} // namespace Slic3r
