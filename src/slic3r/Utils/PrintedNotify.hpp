#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <string>

namespace Slic3r {

// Decides what the user's phone is told about a print: what its lock screen card shows, and when
// something is worth a notification. It is given what the printer is doing every few seconds
// (hubcore.js, card()) and answers with the message for the relay, or nothing. It knows no
// printer, no network and no clock of its own, so it can be tested by itself.
class PrintedNotify
{
public:
    // `card` is hubcore's: {on, key, mode, label, job, pct, left, layer, layers, msg, took, grams, bed,
    // alert: {id, title, msg, again}}. `printer` is the live printer's id. `now` is in seconds.
    // Returns {t:"push", run, card?, alert?}, or null when there is nothing to say.
    nlohmann::json step(const nlohmann::json& card, const std::string& printer, long long now);

    // The line to the relay is new: the card is sent again at the next step.
    void again() { m_sent = 0; }

    // What has to outlive the app being closed in the middle of a print.
    nlohmann::json kept() const;
    void           restore(const nlohmann::json& kept);

private:
    std::string m_run, m_key, m_printer; // the print being followed
    bool        m_over{true};            // it has ended (and the card with it)
    bool        m_low{false};            // its first layer was seen being printed
    bool        m_first{false};          // and its end has been told
    bool        m_started{false};
    std::string m_job;
    std::string m_alert;                 // the problem showing now
    std::map<std::string, long long> m_told; // when each problem was last told
    long long   m_sent{0};
    nlohmann::json m_last;               // the card as last sent
    nlohmann::json m_end;                // the print's ending, until it has been sent three times
    long long   m_end_at{0};
    int         m_ends{0};
    long long   m_bed_until{0};          // waiting for the bed to cool
    bool        m_bed_hot{false};
};

} // namespace Slic3r
