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

} // namespace Slic3r
