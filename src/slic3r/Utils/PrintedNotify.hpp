#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <vector>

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

    const std::string&    run() const { return m_run; }
    const nlohmann::json& now() const { return m_now; } // the card as it stands, sent or not
    bool                  over() const { return m_over; }

private:
    nlohmann::json m_now;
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

// The same for several printers: one card for all of them. It begins when the first one starts printing and goes when the last
// one is done. With one printer in it, it is that printer's own card; with more, a row for each (the card's "rows").
class PrintedNotifyAll
{
public:
    // `printers`: [{id, name, card}] (bridge.js, cards). Returns the messages for the relay.
    std::vector<nlohmann::json> step(const nlohmann::json& printers, long long now);
    void                        again();
    nlohmann::json              kept() const;
    void                        restore(const nlohmann::json& kept);
    bool                        printing() const;

private:
    struct One
    {
        PrintedNotify notify;
        std::string   name, mode;
        nlohmann::json shown;        // its part of the card: how it ended stays, also when the printer has gone idle since
        bool          in{false};     // on the card
        long long     seen{0};       // last heard of
        long long     ended{0};
    };
    nlohmann::json together() const;
    std::map<std::string, One> m_all;
    std::string    m_run;            // the card on the phone, empty when there is none
    nlohmann::json m_last, m_final;  // as last sent with rows; the last card's ending
    std::string    m_final_run;
    long long      m_sent{0}, m_began{0};
};

} // namespace Slic3r
