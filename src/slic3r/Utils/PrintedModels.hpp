#pragma once

#include <cctype>
#include <string>

namespace Slic3r {

// Every printer printed can be set up with, in one place. The pages keep the same keys
// (resources/web/printed/printers.js, P3D_MODELS).
struct PrintedModel
{
    const char* key;       // printed's own short name, saved with the printer
    const char* name;      // the slicer's printer_model
    bool        creality;  // talks to Creality's socket (PrintedK2Link), no access code
    bool        pictures;  // Bambu only: the camera sends pictures on port 6000, not video
    bool        usr_data;  // Creality only: keeps its files under /usr/data, not /mnt/UDISK
    const char* family;    // Creality only: its generic filaments are named "@Creality <family>-all"
    const char* nozzles;   // Creality only: the nozzle sizes its profiles come in
    const char* codes;     // Creality only: how the printer names itself (GET /info)
};

inline const PrintedModel* printed_models(size_t& count)
{
    static const PrintedModel MODELS[] = {
        {"a1mini", "Bambu Lab A1 mini",   false, true,  false, "", "", ""},
        {"a1",     "Bambu Lab A1",        false, true,  false, "", "", ""},
        {"p1p",    "Bambu Lab P1P",       false, true,  false, "", "", ""},
        {"p1s",    "Bambu Lab P1S",       false, true,  false, "", "", ""},
        {"p2s",    "Bambu Lab P2S",       false, false, false, "", "", ""},
        {"x1c",    "Bambu Lab X1 Carbon", false, false, false, "", "", ""},
        {"x1e",    "Bambu Lab X1E",       false, false, false, "", "", ""},
        {"h2s",    "Bambu Lab H2S",       false, false, false, "", "", ""},
        {"h2d",    "Bambu Lab H2D",       false, false, false, "", "", ""},
        {"h2c",    "Bambu Lab H2C",       false, false, false, "", "", ""},
        {"x2d",    "Bambu Lab X2D",       false, false, false, "", "", ""},
        {"k2",     "Creality K2",         true,  false, false, "K2", "0.2;0.4;0.6;0.8", "F021"},
        {"k2pro",  "Creality K2 Pro",     true,  false, false, "K2", "0.2;0.4;0.6;0.8", "F012"},
        {"k2plus", "Creality K2 Plus",    true,  false, false, "K2", "0.2;0.4;0.6;0.8", "F008"},
        {"k1",     "Creality K1",         true,  false, true,  "K1", "0.4;0.6;0.8", "K1;K1_CFS-C"},
        {"k1c",    "Creality K1C",        true,  false, true,  "K1", "0.4;0.6;0.8", "K1C;K1C_CFS-C"},
        {"k1max",  "Creality K1 Max",     true,  false, true,  "K1", "0.4;0.6;0.8", "K1 Max;K1 Max_CFS-C"},
        {"k1se",   "Creality K1 SE",      true,  false, true,  "K1", "0.4;0.6;0.8", "K1 SE;K1 SE_CFS-C"},
        {"ender-3v3",     "Creality Ender-3 V3",      true, false, true, "Ender-3V3", "0.4;0.6;0.8", "F001;Ender-3 V3"},
        {"ender-3v3ke",   "Creality Ender-3 V3 KE",   true, false, true, "Ender-3V3", "0.2;0.4;0.6;0.8", "F005;Ender-3 V3 KE"},
        {"ender-3v3plus", "Creality Ender-3 V3 Plus", true, false, true, "Ender-3V3", "0.4;0.6;0.8", "F002;Ender-3 V3 Plus"},
    };
    count = sizeof(MODELS) / sizeof(MODELS[0]);
    return MODELS;
}

// By printed's key ("x2d"), or nullptr.
inline const PrintedModel* printed_model(const std::string& key)
{
    size_t n = 0;
    const PrintedModel* m = printed_models(n);
    for (size_t i = 0; i < n; ++i)
        if (key == m[i].key)
            return &m[i];
    return nullptr;
}

// By the slicer's printer_model ("Bambu Lab X2D"), spaces and case aside, or nullptr.
inline const PrintedModel* printed_model_named(const std::string& name)
{
    auto plain = [](const std::string& s) {
        std::string out;
        for (const char c : s)
            if (c != ' ')
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string want = plain(name);
    size_t n = 0;
    const PrintedModel* m = printed_models(n);
    for (size_t i = 0; i < n; ++i)
        if (want == plain(m[i].name))
            return &m[i];
    return nullptr;
}

// True when a Creality that names itself `code` is the model `key`.
inline bool printed_model_has_code(const std::string& key, const std::string& code)
{
    const PrintedModel* m = printed_model(key);
    return m != nullptr && !code.empty() && (";" + std::string(m->codes) + ";").find(";" + code + ";") != std::string::npos;
}

// The model a printer announced itself as on the network (a Bambu Lab printer's SSDP code, a Creality's GET /info
// name), as printed's key, or "" when unknown. The same codes as bridge.js (P3D_MODELS codes).
inline std::string printed_model_from_code(const std::string& code)
{
    if (code.empty())
        return {};
    static const char* BAMBU[][2] = {{"N1", "a1mini"}, {"N2S", "a1"}, {"C11", "p1p"}, {"C12", "p1s"}, {"N7", "p2s"},
                                     {"3DPrinter-X1-Carbon", "x1c"}, {"BL-P001", "x1c"}, {"C13", "x1e"}, {"O1S", "h2s"},
                                     {"O1D", "h2d"}, {"O1C", "h2c"}, {"O1C2", "h2c"}, {"N6", "x2d"}};
    for (const auto& b : BAMBU)
        if (code == b[0])
            return b[1];
    size_t n = 0;
    const PrintedModel* m = printed_models(n);
    for (size_t i = 0; i < n; ++i)
        if (m[i].creality && printed_model_has_code(m[i].key, code))
            return m[i].key;
    return {};
}

inline bool printed_is_creality(const std::string& key)
{
    const PrintedModel* m = printed_model(key);
    return m != nullptr && m->creality;
}

} // namespace Slic3r
