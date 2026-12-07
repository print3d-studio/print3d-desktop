#pragma once

#include <functional>
#include <memory>
#include <string>

namespace Slic3r {

// Finds printers on the local network so setup does not need an address typed in. A Bambu Lab
// printer announces itself every few seconds with a small UDP notice (SSDP style, ports 2021
// and 1990) that carries its address, serial number, model code and name. This class only
// listens for those notices, and asks once for them to be repeated; it never connects to a
// printer and learns nothing that needs the access code.
//
// Everything runs on the finder's own thread. `found` is called on that thread, once per
// notice heard; the owner is expected to hop to its own thread and to drop repeats.
class PrintedFinder
{
public:
    struct Printer
    {
        std::string host;     // the address to connect to
        std::string serial;
        std::string model;    // the maker's model code, such as "N6"
        std::string name;     // the name set on the printer, may be empty
        bool        lan_only{false}; // LAN Only Mode is on
        bool        creality{false};
    };
    using Found = std::function<void(const Printer&)>;

    explicit PrintedFinder(Found found);
    ~PrintedFinder();
    PrintedFinder(const PrintedFinder&) = delete;
    PrintedFinder& operator=(const PrintedFinder&) = delete;

    // Listens for the next `seconds`; calling again while listening moves the end later.
    void listen(int seconds);

    // A Creality printer does not announce itself, so it is asked: a small question goes to every address on
    // this computer's own network (the 254 around its address), and whoever answers is tried on Creality's
    // port (9999) and asked for its model code (GET /info). If no Creality answered, the other addresses are
    // tried one by one, which takes about 20 seconds. Calling again while it runs does nothing.
    void ask_creality();

    // Reads a Creality printer's answer to /info. Returns false when it is not one. Exposed for tests.
    static bool parse_creality(const std::string& answer, const std::string& host, Printer& out);

    // Reads one notice. Returns false when it is not a printer's. Exposed for tests.
    static bool parse(const std::string& notice, const std::string& sender, Printer& out);

private:
    class Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace Slic3r
