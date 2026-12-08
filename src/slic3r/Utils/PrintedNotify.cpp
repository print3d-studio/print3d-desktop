#include "PrintedNotify.hpp"

#include <algorithm>

namespace Slic3r {

using json = nlohmann::json;

namespace {

std::string text(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

long long number(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? static_cast<long long>(it->get<double>()) : 0;
}

bool active(const std::string& mode) { return mode == "ready" || mode == "printing" || mode == "paused" || mode == "needs"; }

// "2h 6m", as the pages write it.
std::string length(long long seconds)
{
    const long long m = std::max<long long>(1, (seconds + 30) / 60);
    if (m < 60)
        return std::to_string(m) + "m";
    return std::to_string(m / 60) + "h" + (m % 60 ? " " + std::to_string(m % 60) + "m" : "");
}

constexpr long long PROGRESS_EVERY = 10;       // every time the percentage moves (a hundred times a print at most), but not more often than this
constexpr long long ANYWAY_EVERY   = 5 * 60;   // and this often even when it has not
constexpr long long SAME_PROBLEM   = 60 * 60;  // a problem that comes and goes is told once an hour
constexpr long long BED_WATCH      = 2 * 3600; // a closed printer cools slowly
constexpr long long BED_COOL       = 40;

} // namespace

json PrintedNotify::kept() const
{
    return {{"run", m_run}, {"key", m_key}, {"printer", m_printer}, {"over", m_over}, {"first", m_first}, {"low", m_low}, {"job", m_job}};
}

void PrintedNotify::restore(const json& k)
{
    if (!k.is_object() || text(k, "run").empty())
        return;
    m_run     = text(k, "run");
    m_key     = text(k, "key");
    m_printer = text(k, "printer");
    m_job     = text(k, "job");
    m_over    = !k.contains("over") || !k["over"].is_boolean() || k["over"].get<bool>();
    m_first   = k.contains("first") && k["first"].is_boolean() && k["first"].get<bool>();
    m_low     = k.contains("low") && k["low"].is_boolean() && k["low"].get<bool>();
}

json PrintedNotify::step(const json& in, const std::string& printer, long long now)
{
    if (!in.is_object() || !in.contains("on") || !in["on"].is_boolean() || !in["on"].get<bool>())
        return json(); // the printer is not reachable: the phone says by itself when the news gets old
    const std::string mode = text(in, "mode");
    if (mode.empty())
        return json();
    const bool begin = !m_started; // the first look since the app was opened: nothing old is told as news
    m_started        = true;

    json alert;
    auto tell = [&alert](const char* kind, const std::string& title, const std::string& body) {
        if (alert.is_null())
            alert = {{"kind", kind}, {"title", title}, {"body", body}};
    };
    const json        p    = in.contains("alert") && in["alert"].is_object() ? in["alert"] : json::object();
    const std::string what = text(p, "id");
    const long long   left = number(in, "left");
    json card = {{"mode", mode}, {"label", text(in, "label")}, {"job", text(in, "job")}, {"pct", number(in, "pct")}, {"left", left},
                 {"doneAt", left > 0 && (mode == "printing" || mode == "ready") ? now + left : 0}, {"layer", number(in, "layer")},
                 {"layers", number(in, "layers")}, {"msg", text(in, "msg")}, {"took", number(in, "took")}, {"grams", number(in, "grams")}};
    // The last minute has no time left to count: the card keeps the time it was going to be done (or now, once that is past).
    if (mode == "printing" && left <= 0 && number(in, "pct") >= 50)
        card["doneAt"] = std::max(now, m_last.is_object() ? number(m_last, "doneAt") : 0LL);
    const std::string job = card["job"].get<std::string>();
    m_now = card;
    json out = {{"t", "push"}};

    if (active(mode)) {
        m_end       = json();
        const std::string key = text(in, "key");
        if (m_over || m_run.empty() || key != m_key || printer != m_printer) {
            m_run       = "r" + std::to_string(now);
            m_key       = key;
            m_printer   = printer;
            m_over      = false;
            m_low       = false;
            m_first     = false;
            m_bed_until = 0;
            m_sent      = 0;
        }
        if (mode != "needs") // (then the card's big line is the problem, not the print)
            m_job = job;
        const long long layer = number(in, "layer"), layers = number(in, "layers");
        if (layer < 2)
            m_low = true;
        // The problem first: it may be the only thing worth hearing.
        if (what != m_alert && !what.empty()) {
            const auto told = m_told.find(what);
            const bool soon = told != m_told.end() && now - told->second < (p.value("again", false) ? 120 : SAME_PROBLEM);
            if (!begin && !soon)
                tell("needs", text(p, "title"), text(p, "msg"));
            if (begin || !soon)
                m_told[what] = now;
        }
        m_alert = what;
        if (!m_first && layer >= 2 && layers > 2 && mode == "printing") {
            m_first = true;
            if (m_low && !begin)
                tell("first", "First Layer Is Done", "A good time to look at " + m_job + ".");
        }
        const bool changed = m_last.is_null() || m_last["mode"] != card["mode"] || m_last["label"] != card["label"] || m_last["job"] != card["job"] || m_last["msg"] != card["msg"];
        const bool moved   = !m_last.is_null() && m_last["pct"] != card["pct"];
        if (m_sent == 0 || changed || (moved && now - m_sent >= PROGRESS_EVERY) || now - m_sent >= ANYWAY_EVERY) {
            out["card"] = card;
            m_sent      = now;
            m_last      = card;
        }
        out["run"] = m_run;
        if (!alert.is_null())
            out["alert"] = alert;
        return out.contains("card") || out.contains("alert") ? out : json();
    }

    m_alert.clear();
    if (!m_over && !m_run.empty()) {
        // The print that was being followed has ended, or another printer was picked meanwhile.
        m_over = true;
        m_last = json();
        m_sent = 0;
        if (printer != m_printer)
            card["mode"] = "idle";
        else if (mode == "done") {
            const long long took = number(in, "took");
            tell("done", "Print Complete", m_job + " is done." + (took > 0 ? " Completion time " + length(took) + "." : ""));
            m_bed_until = now + BED_WATCH;
            m_bed_hot   = false;
        } else if (mode == "failed")
            tell("needs", text(p, "title").empty() ? std::string("The Print Failed") : text(p, "title"),
                 text(p, "msg").empty() ? "Open PRINT3D to see what happened." : text(p, "msg"));
        out["run"]  = m_run;
        out["card"] = card;
        if (!alert.is_null())
            out["alert"] = alert;
        // Sent again after 20 and 60 seconds: a finished print whose phone never heard of it was seen on 2026-12-07. The relay
        // tells the phone once.
        m_end          = out;
        m_end["again"] = true;
        m_end_at       = now;
        m_ends         = 0;
        return out;
    }
    if (!m_end.is_null() && printer == m_printer && now - m_end_at >= (m_ends == 0 ? 20 : 60)) {
        const json once_more = m_end;
        if (++m_ends >= 2)
            m_end = json();
        return once_more;
    }
    if (m_bed_until > 0 && printer == m_printer) {
        const long long bed = number(in, "bed");
        if (now > m_bed_until)
            m_bed_until = 0;
        else if (bed > BED_COOL + 3)
            m_bed_hot = true;
        else if (bed > 0 && bed <= BED_COOL) {
            m_bed_until = 0;
            if (m_bed_hot) {
                out["run"]   = m_run;
                out["alert"] = {{"kind", "bed"}, {"title", "Bed Is Cool"}, {"body", m_job + " is ready to take off."}};
                return out;
            }
        }
    }
    return json();
}

constexpr long long LOST = 10 * 60; // a printer not heard of for this long is taken off a card it shares

bool PrintedNotifyAll::printing() const
{
    for (const auto& [id, o] : m_all)
        if (o.in && active(o.mode))
            return true;
    return false;
}

void PrintedNotifyAll::again()
{
    for (auto& [id, o] : m_all)
        o.notify.again();
    m_sent = 0;
}

json PrintedNotifyAll::kept() const
{
    json ones = json::object();
    for (const auto& [id, o] : m_all)
        if (!o.notify.run().empty())
            ones[id] = {{"one", o.notify.kept()}, {"in", o.in}, {"mode", o.mode}, {"name", o.name}};
    return {{"all", ones}, {"group", m_run}};
}

void PrintedNotifyAll::restore(const json& k)
{
    if (!k.is_object())
        return;
    if (!text(k, "run").empty()) { // kept by a version that followed one printer
        One& o = m_all[text(k, "printer")];
        o.notify.restore(k);
        o.in   = !o.notify.over();
        o.mode = o.in ? "printing" : "idle";
        m_run  = o.in ? text(k, "run") : std::string();
        return;
    }
    m_run = text(k, "group");
    if (k.contains("all") && k["all"].is_object())
        for (const auto& [id, v] : k["all"].items()) {
            if (!v.is_object() || !v.contains("one"))
                continue;
            One& o = m_all[id];
            o.notify.restore(v["one"]);
            o.name = text(v, "name");
            o.mode = text(v, "mode");
            o.in   = !m_run.empty() && v.contains("in") && v["in"].is_boolean() && v["in"].get<bool>();
        }
}

// Everybody on the card: whoever needs somebody first, then the next to finish, the finished ones last.
json PrintedNotifyAll::together() const
{
    struct Row { int order; long long done; const One* o; };
    std::vector<Row> rows;
    int              busy = 0;
    for (const auto& [id, o] : m_all) {
        if (!o.in || o.shown.is_null())
            continue;
        const long long done = active(o.mode) ? number(o.shown, "doneAt") : o.ended;
        busy += active(o.mode) ? 1 : 0;
        rows.push_back({o.mode == "needs" ? 0 : o.mode == "failed" ? 1 : o.mode == "printing" ? 2 : o.mode == "ready" ? 3 : o.mode == "paused" ? 4 : 5, done > 0 ? done : 1LL << 40, &o});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.order != b.order ? a.order < b.order : a.done < b.done; });
    if (rows.empty())
        return json();
    json list = json::array();
    for (const Row& r : rows) {
        const json& c = r.o->shown;
        std::string msg;
        if (r.o->mode == "needs" || r.o->mode == "failed")
            msg = text(c, "msg").empty() ? text(c, "job") : text(c, "msg");
        list.push_back({{"name", r.o->name}, {"mode", r.o->mode}, {"pct", r.o->mode == "done" ? 100 : number(c, "pct")},
                        {"doneAt", active(r.o->mode) ? number(c, "doneAt") : r.o->ended}, {"msg", msg}});
        if (list.size() == 3)
            break;
    }
    json out = rows.front().o->shown; // what the small one at the top of the screen shows, and a phone that knows no rows
    if (busy > 0 && !active(rows.front().o->mode)) // (a failed one comes first in the list, but the card is still going)
        for (const Row& r : rows)
            if (active(r.o->mode)) {
                out = r.o->shown;
                break;
            }
    if (busy > 0)
        out["label"] = rows.front().o->mode == "needs" ? std::string("Needs You") : std::to_string(busy) + " Printing";
    else {
        const auto has = [&rows](const char* mode) { return std::any_of(rows.begin(), rows.end(), [mode](const Row& r) { return r.o->mode == mode; }); };
        out["mode"]  = has("failed") ? "failed" : has("done") ? "done" : "stopped";
        out["label"] = has("failed") ? "Print Failed" : has("done") ? "All Done" : "Stopped";
    }
    out["rows"] = std::move(list);
    return out;
}

std::vector<json> PrintedNotifyAll::step(const json& printers, long long now)
{
    std::vector<json> out;
    if (!printers.is_array())
        return out;
    if (m_began == 0)
        m_began = now;
    struct Said { One* one; std::string id; json message; };
    std::vector<Said> said;
    for (const json& p : printers) {
        if (!p.is_object() || !p.contains("card") || !p["card"].is_object())
            continue;
        const std::string id = text(p, "id");
        One&              o  = m_all[id];
        o.name = text(p, "name");
        const json& card = p["card"];
        if (!card.contains("on") || !card["on"].is_boolean() || !card["on"].get<bool>())
            continue;
        const json message = o.notify.step(card, id, now);
        const bool was     = active(o.mode);
        o.seen = now;
        const std::string mode = text(card, "mode");
        // How it ended stays on a card that others are still on.
        if (active(mode) || was || !o.in) {
            o.mode  = mode == "idle" && was ? std::string("stopped") : mode;
            o.shown = o.notify.now();
        }
        if (active(o.mode)) {
            if (m_run.empty()) {
                for (auto& [other, x] : m_all)
                    x.in = false;
                m_run  = o.notify.run();
                m_last = json();
                m_sent = 0;
            }
            o.in = true;
        } else if (was || o.ended == 0)
            o.ended = now;
        if (!message.is_null())
            said.push_back({&o, id, message});
    }
    // One that was switched off in the middle of it does not keep the others' card up for ever.
    int many = 0, busy = 0;
    for (auto& [id, o] : m_all) {
        const long long heard = o.seen > 0 ? o.seen : m_began;
        if (o.in && active(o.mode) && now - heard > LOST && m_all.size() > 1)
            o.in = false;
        many += o.in ? 1 : 0;
        busy += o.in && active(o.mode) ? 1 : 0;
    }
    const bool ends = !m_run.empty() && busy == 0;
    // Just started again: give every printer on the card a moment to be heard before it is drawn anew.
    bool waiting = false;
    for (const auto& [id, o] : m_all)
        waiting = waiting || (o.in && o.shown.is_null() && now - m_began < 30);
    json card = many > 1 && !waiting ? together() : json();
    // Alerts say which printer they are about as soon as there is more than one.
    for (Said& s : said) {
        json& m = s.message;
        if (m.contains("alert") && m["alert"].is_object() && printers.size() > 1)
            m["alert"]["title"] = s.one->name + ": " + text(m["alert"], "title");
        m["who"] = text(m, "run"); // its own print: the relay tells each print's news once
        const bool repeat = m.contains("again");
        if (repeat && m_run.empty() && !m_final.is_null()) {
            m["run"]  = m_final_run;
            m["card"] = m_final;
        } else if (!m_run.empty()) {
            m["run"] = m_run;
            if (many > 1 || !s.one->in)
                m.erase("card"); // all of them together, below; or of a print that is over, while another has the card
        }
        if (!m.contains("card") && !m.contains("alert"))
            continue;
        out.push_back(m);
    }
    if (many > 1 && !card.is_null()) {
        const auto changed = [](const json& a, const json& b) {
            if (!a.is_object() || a["label"] != b["label"] || a["mode"] != b["mode"] || a["rows"].size() != b["rows"].size())
                return true;
            for (size_t i = 0; i < a["rows"].size(); ++i)
                if (a["rows"][i]["name"] != b["rows"][i]["name"] || a["rows"][i]["mode"] != b["rows"][i]["mode"] || a["rows"][i]["msg"] != b["rows"][i]["msg"])
                    return true;
            return false;
        };
        bool moved = false;
        if (m_last.is_object() && m_last["rows"].size() == card["rows"].size())
            for (size_t i = 0; i < card["rows"].size(); ++i)
                moved = moved || m_last["rows"][i]["pct"] != card["rows"][i]["pct"];
        if (m_sent == 0 || ends || changed(m_last, card) || (moved && now - m_sent >= PROGRESS_EVERY) || now - m_sent >= ANYWAY_EVERY) {
            // With the first alert, or by itself.
            json* with = nullptr;
            for (json& m : out)
                if (!m.contains("again") && m.contains("alert") && with == nullptr)
                    with = &m;
            if (with == nullptr) {
                out.push_back({{"t", "push"}, {"run", m_run}});
                with = &out.back();
            }
            (*with)["card"] = card;
            m_sent = now;
            m_last = card;
        }
    }
    if (ends) {
        m_final     = many > 1 ? card : json();
        m_final_run = m_run;
        m_run.clear();
        m_last = json();
        m_sent = 0;
        for (auto& [id, o] : m_all)
            o.in = false;
    }
    return out;
}

} // namespace Slic3r
