#include "PrintedSend.hpp"
#include "Widgets/StateColor.hpp"

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "MainFrame.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "PrintedEasy.hpp"
#include "PrintedHub.hpp"

#include "libslic3r/Format/ProjectStrategy.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/GCode/ThumbnailData.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/ProjectTask.hpp"

#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>

#include <nlohmann/json.hpp>

#include <wx/colour.h>
#include <wx/dialog.h>
#include <wx/image.h>
#include <wx/base64.h>
#include <wx/mstream.h>
#include <wx/sizer.h>
#include <wx/utils.h>

#include "libslic3r/Utils.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <exception>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Slic3r {
namespace GUI {

using json = nlohmann::json;
namespace fs = boost::filesystem;

namespace {

// The file's name on the printer: plain letters, digits, "_", "-" and "." only, which is
// also all hubcore.js lets through when it starts the print.
std::string remote_name(const std::string& project)
{
    std::string out;
    for (const char c : project) {
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (plain)
            out += c;
        else if (!out.empty() && out.back() != '_')
            out += '_';
        if (out.size() >= 48)
            break;
    }
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    if (out.empty())
        out = "printed";
    return out + ".gcode.3mf";
}

// The plate's picture as a PNG beside the sliced file; an empty string when there is none.
std::string save_thumbnail(const ThumbnailData& data, const fs::path& file)
{
    if (!data.is_valid() || data.pixels.size() < static_cast<size_t>(data.width) * data.height * 4)
        return {};
    wxImage image(static_cast<int>(data.width), static_cast<int>(data.height));
    image.InitAlpha();
    for (unsigned int r = 0; r < data.height; ++r) {
        const unsigned int rr = (data.height - 1 - r) * data.width;
        for (unsigned int c = 0; c < data.width; ++c) {
            const unsigned char* px = data.pixels.data() + 4 * (rr + c);
            image.SetRGB(static_cast<int>(c), static_cast<int>(r), px[0], px[1], px[2]);
            image.SetAlpha(static_cast<int>(c), static_cast<int>(r), px[3]);
        }
    }
    if (!image.SaveFile(from_path(file), wxBITMAP_TYPE_PNG))
        return {};
    return file_url_from_path(file).utf8_string() + "?" + std::to_string(std::time(nullptr));
}

// Home's Print History cards cannot load pictures from PRINT3D's data folder (the page may only
// read its own folder), so the card's picture travels inside the page as a small JPEG.
std::string history_picture(const fs::path& png)
{
    wxImage image;
    if (!image.LoadFile(from_path(png), wxBITMAP_TYPE_PNG) || !image.IsOk() || image.GetWidth() <= 0)
        return {};
    const int w = 360, h = std::max(1, image.GetHeight() * w / image.GetWidth());
    image.Rescale(w, h, wxIMAGE_QUALITY_HIGH);
    // Kept as a PNG with its clear background, so Home can put it on any tile colour.
    wxMemoryOutputStream out;
    if (!image.SaveFile(out, wxBITMAP_TYPE_PNG))
        return {};
    std::vector<char> bytes(out.GetSize());
    out.CopyTo(bytes.data(), bytes.size());
    return "data:image/png;base64," + std::string(wxBase64Encode(bytes.data(), bytes.size()).utf8_str());
}

std::string text_at(const DynamicPrintConfig& cfg, const char* key, size_t idx)
{
    const auto* opt = cfg.option<ConfigOptionStrings>(key);
    return opt != nullptr && idx < opt->values.size() ? opt->values[idx] : std::string();
}

double number_at(const DynamicPrintConfig& cfg, const char* key, size_t idx)
{
    const auto* opt = cfg.option<ConfigOptionFloats>(key);
    return opt != nullptr && idx < opt->values.size() ? opt->values[idx] : 0.0;
}

// printed's own key for a printer it knows ("x2d", "k2"); empty for any other.
std::string model_key(const std::string& printer_model)
{
    const PrintedModel* m = printed_model_named(printer_model);
    return m != nullptr ? m->key : std::string();
}

// The build plate in the words on the plate itself.
const char* build_plate_name(BedType type)
{
    switch (type) {
    case btPC: return "Cool Plate";
    case btEP: return "Engineering Plate";
    case btPEI: return "Smooth PEI Plate";
    case btPTE: return "Textured PEI Plate";
    case btPCT: return "Textured Cool Plate";
    case btSuperTack: return "Cool Plate SuperTack";
    default: return "";
    }
}

class PrintedSendDialog : public wxDialog
{
public:
    PrintedSendDialog(wxWindow* parent, int rows)
        : wxDialog(parent, wxID_ANY, _L("Send To Printer"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
    {
        SetBackgroundColour(StateColor::darkModeColorFor(wxColour(5, 6, 7)));
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(new PrintedWebPage(this, "send.html"), 1, wxEXPAND);
        SetSizer(sizer);
        // Tall enough for one line per filament, so the filament card has no empty space.
        SetClientSize(FromDIP(wxSize(560, 428 + 57 * std::clamp(rows, 1, 5))));
        CentreOnParent();
    }
};

// Print History's kept files: <time>.png, <time>.gcode.3mf and <time>.json for each send.
fs::path history_dir() { return fs::path(data_dir()) / "printed" / "history"; }

void prune_history(const fs::path& dir)
{
    boost::system::error_code ec;
    std::set<std::string>     stamps;
    std::vector<fs::path>     files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        files.push_back(it->path());
        stamps.insert(name.substr(0, name.find('.')));
    }
    if (stamps.size() <= 40)
        return;
    // Same-length decimal times sort in time order.
    std::vector<std::string> order(stamps.begin(), stamps.end());
    std::sort(order.begin(), order.end(), [](const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
    const std::set<std::string> old(order.begin(), order.end() - 40);
    for (const fs::path& f : files) {
        const std::string name = f.filename().string();
        if (old.count(name.substr(0, name.find('.'))) != 0)
            fs::remove(f, ec);
    }
}

// The printer the plate's G-code says it was sliced for, or empty when it does not say. The slicers write it with their other
// settings, near the start (Bambu) or the end (the others) of the file. Asked often, so the last answer is kept.
std::string gcode_printer(const std::string& path)
{
    static std::string    last_path, last_answer;
    static std::time_t    last_time = 0;
    static std::uintmax_t last_size = 0;
    boost::system::error_code ec;
    const std::uintmax_t size = path.empty() ? 0 : fs::file_size(fs::path(path), ec);
    if (path.empty() || ec || size == 0)
        return {};
    const std::time_t time = fs::last_write_time(fs::path(path), ec);
    if (path == last_path && time == last_time && size == last_size)
        return last_answer;
    last_path = path;
    last_time = time;
    last_size = size;
    last_answer.clear();
    boost::nowide::ifstream in(path, std::ios::binary);
    const std::uintmax_t    part = 512 * 1024;
    for (const std::uintmax_t from : {std::uintmax_t(0), size > part ? size - part : std::uintmax_t(0)}) {
        std::string text(static_cast<size_t>(std::min(part, size - from)), '\0');
        in.clear();
        in.seekg(static_cast<std::streamoff>(from));
        in.read(&text[0], static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
        const std::string key = "\n; printer_model = ";
        const size_t      at  = text.find(key);
        if (at != std::string::npos) {
            const size_t start = at + key.size();
            last_answer = text.substr(start, text.find_first_of("\r\n", start) - start);
            break;
        }
    }
    return last_answer;
}

// The window that shows what will be printed, until it is sent or closed.
void open_send_window(const json& job, const fs::path& file)
{
    PrintedHub& hub = PrintedHub::get();
    hub.set_job(job, file.string());
    PrintedSendDialog dialog(wxGetApp().mainframe, static_cast<int>(job.value("filaments", json::array()).size()));
    // The page asks to be closed through the hub; the flag covers a request that is still
    // on its way when the window has already gone.
    auto open = std::make_shared<bool>(true);
    hub.set_job_closer([open, &dialog] {
        if (*open && dialog.IsModal())
            dialog.EndModal(wxID_OK);
    });
    dialog.ShowModal();
    *open = false;
    hub.set_job_closer(nullptr);
    hub.clear_job();
}

} // namespace

bool printed_wrong_printer(Plater* plater)
{
    if (plater == nullptr || !(plater->only_gcode_mode() || plater->using_exported_file()) || !PrintedHub::get().has_printer())
        return false;
    const json job = printed_plate_json(plater);
    return job.value("sliced", false) && job.value("model", std::string()) != PrintedHub::get().printer_model();
}

json printed_plate_json(Plater* plater)
{
    json job = json::object();
    if (plater == nullptr)
        return job;
    PartPlateList& plates = plater->get_partplate_list();
    PartPlate*     plate  = plates.get_curr_plate();
    const PresetBundle&      bundle = *wxGetApp().preset_bundle;
    const DynamicPrintConfig cfg    = bundle.full_config();
    std::string              name   = into_u8(plater->get_project_name());
    // A project that was never saved has no name of its own: its first model on this plate names the print (the printer's
    // screen, the phone and Print History would say "Untitled" for every one).
    if (plate != nullptr && (name.empty() || name == into_u8(_L("Untitled"))))
        for (const ModelObject* object : plate->get_objects_on_this_plate())
            if (object != nullptr && !object->name.empty()) {
                const fs::path  called(object->name);
                const std::string ext = boost::algorithm::to_lower_copy(called.extension().string());
                name = std::set<std::string>{".stl", ".obj", ".step", ".stp", ".3mf", ".amf", ".svg", ".drc", ".ply"}.count(ext) ? called.stem().string() : object->name;
                break;
            }
    const auto*              pm_opt = cfg.option<ConfigOptionString>("printer_model");
    std::string              printer_model = pm_opt != nullptr ? pm_opt->value : std::string();
    // An already sliced file was made for the printer it names, not for the one Prepare happens to be on.
    if ((plater->only_gcode_mode() || plater->using_exported_file()) && plate != nullptr && plate->is_slice_result_valid()) {
        std::string path = plater->only_gcode_mode() ? into_u8(plater->get_last_loaded_gcode()) : std::string();
        if (path.empty() && plate->get_slice_result() != nullptr)
            path = plate->get_slice_result()->filename;
        const std::string made_for = gcode_printer(path.empty() ? plate->get_tmp_gcode_path() : path);
        if (!made_for.empty())
            printer_model = made_for;
    }

    job["name"]          = name.empty() ? std::string("Untitled") : name;
    job["objects"]       = static_cast<int>(plater->model().objects.size());
    job["plate"]         = plates.get_curr_plate_index() + 1;
    job["plates"]        = plates.get_plate_count();
    job["plate_name"]    = plate != nullptr ? plate->get_plate_name() : std::string();
    job["build_plate"]   = plate != nullptr ? std::string(build_plate_name(plate->get_bed_type(true))) : std::string();
    job["printer_model"] = printer_model;
    job["model"]         = model_key(printer_model);
    job["slots"]         = static_cast<int>(bundle.filament_presets.size());
    job["slicing"]       = plater->is_background_process_slicing();
    job["sliced"]        = plate != nullptr && plate->is_slice_result_valid();
    // Two nozzles: which one each filament is sliced for (1 left, 2 right).
    const auto*            nozzle_opt = cfg.option<ConfigOptionFloats>("nozzle_diameter");
    const bool             two_nozzles = nozzle_opt != nullptr && nozzle_opt->values.size() > 1;
    const std::vector<int> nozzle_of = plate != nullptr && two_nozzles ? plate->get_real_filament_maps(bundle.project_config) : std::vector<int>();
    job["nozzles"]       = two_nozzles ? 2 : 1;
    job["sport"]         = printed_easy_sport();
    job["seconds"]       = 0;
    job["grams"]         = 0.0;
    job["filaments"]     = json::array();

    if (plate == nullptr || !plate->is_slice_result_valid())
        return job;
    if (const GCodeProcessorResult* result = plate->get_slice_result(); result != nullptr) {
        const PrintEstimatedStatistics& stats = result->print_statistics;
        job["seconds"] = static_cast<long long>(std::llround(stats.modes[0].time));
        double total = 0.0;
        for (const auto& [idx, volume] : stats.total_volumes_per_extruder) {
            // mm3 x g/cm3 / 1000 = grams
            const double grams = volume * number_at(cfg, "filament_density", idx) / 1000.0;
            total += grams;
            job["filaments"].push_back({{"index", static_cast<int>(idx)},
                                        {"type", text_at(cfg, "filament_type", idx)},
                                        {"color", text_at(cfg, "filament_colour", idx)},
                                        {"grams", std::round(grams * 10.0) / 10.0},
                                        {"price", number_at(cfg, "filament_cost", idx)}}); // dollars per kilogram, as the slicer has it
            if (idx < nozzle_of.size() && (nozzle_of[idx] == 1 || nozzle_of[idx] == 2))
                job["filaments"].back()["nozzle"] = nozzle_of[idx];
        }
        job["grams"] = std::round(total * 10.0) / 10.0;
    }
    return job;
}

void printed_send_plate(Plater* plater, int plate_idx)
{
    if (plater == nullptr)
        return;
    PrintedHub& hub = PrintedHub::get();
    if (!hub.has_printer()) {
        // No printer yet: the Printer tab is where one is added.
        if (wxGetApp().mainframe != nullptr)
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PRINTED_PRINTER));
        return;
    }

    json     to_send;
    fs::path sliced_file;
    try {
        PartPlate* sliced = plater->get_partplate_list().get_plate(plate_idx);
        if (sliced == nullptr || !sliced->is_slice_result_valid()) {
            show_error(plater, _L("Slice the plate first."));
            return;
        }
        // A K2 takes the G-code slicing already wrote; send_gcode would open the slicer's own
        // "Send G-code to printer host" window for a printer that is not Bambu's.
        const bool k2_plate = printed_is_creality(model_key(printed_plate_json(plater).value("printer_model", std::string())));
        // Pack the sliced plate the way it is sent to a printer (gcode and its settings, no model).
        if (!k2_plate && plater->send_gcode(plate_idx, nullptr) < 0) {
            show_error(plater, _L("The sliced file could not be made. Slice the plate again."));
            return;
        }
        PartPlate* plate = plater->get_partplate_list().get_curr_plate();
        if (plate == nullptr)
            return;
        // A K2 takes the plain G-code; Bambu printers the packed .gcode.3mf made above.
        const bool k2 = printed_is_creality(model_key(printed_plate_json(plater).value("printer_model", std::string())));
        fs::path file(plate->get_tmp_gcode_path());
        if (!k2)
            file.replace_extension("3mf");
        if (!fs::exists(file)) {
            show_error(plater, _L("The sliced file could not be made. Slice the plate again."));
            return;
        }

        json job = printed_plate_json(plater);
        job["remote"] = remote_name(job.value("name", std::string()));
        if (k2) // "<name>.gcode.3mf" -> "<name>.gcode"
            job["remote"] = job["remote"].get<std::string>().substr(0, job["remote"].get<std::string>().size() - 4);

        fs::path picture = file;
        picture.replace_extension("send.png");
        job["thumb"] = save_thumbnail(plate->thumbnail_data, picture);
        // Kept for Print History, so the print can be opened or sent again later: the plate's
        // picture, the sliced file, and what this window is shown, all named by the time of the
        // send (the picture above is overwritten by the next send). The newest 40 sends are kept,
        // as many as the history holds.
        {
            boost::system::error_code ec;
            const fs::path            dir = history_dir();
            fs::create_directories(dir, ec);
            const std::string stamp = std::to_string(std::time(nullptr));
            if (!job["thumb"].get<std::string>().empty()) {
                const fs::path kept = dir / (stamp + ".png");
                fs::copy_file(picture, kept, fs::copy_options::overwrite_existing, ec);
                if (!ec)
                    job["history_thumb"] = history_picture(kept);
            }
            const wxString project = plater->get_project_filename(".3mf");
            if (!project.empty())
                job["history_project"] = into_u8(project);
            ec.clear();
            const fs::path sliced = dir / (stamp + ".gcode.3mf");
            // Print Again keeps Bambu's packed file only, for now.
            if (!k2)
                fs::copy_file(file, sliced, fs::copy_options::overwrite_existing, ec);
            if (!k2 && !ec) {
                job["history_file"] = sliced.string();
                boost::nowide::ofstream out((dir / (stamp + ".json")).string());
                out << job.dump();
            }
            prune_history(dir);
        }

        // One filament, and a spool picked on the Easy panel: that is the spool to print with.
        if (printed_easy_on() && printed_easy_spool() >= 0 && job["filaments"].size() == 1)
        {
            job["picks"] = {{std::to_string(job["filaments"][0].value("index", 0)), printed_easy_spool()}};
            // Simple's own choice, not one the user's AI named: if that slot is not on this
            // printer the window picks the best spool that is.
            job["picks_soft"] = true;
        }

        to_send     = job;
        sliced_file = file;
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed: could not prepare the file to send: " << e.what();
        show_error(plater, _L("The sliced file could not be made. Slice the plate again."));
        return;
    }
    open_send_window(to_send, sliced_file);
}

void printed_send_again(const std::string& path)
{
    Plater* plater = wxGetApp().plater();
    if (!PrintedHub::get().has_printer()) {
        if (wxGetApp().mainframe != nullptr)
            wxGetApp().mainframe->select_tab(wxString(TAB_ID_PRINTED_PRINTER));
        return;
    }
    // The page names the file; only one Print History kept is sent.
    boost::system::error_code ec, ec_dir;
    const fs::path    file = fs::canonical(fs::path(path), ec);
    const fs::path    dir  = fs::canonical(history_dir(), ec_dir);
    const std::string name = file.filename().string();
    json              job;
    if (!ec && !ec_dir && file.parent_path() == dir && boost::algorithm::ends_with(name, ".gcode.3mf")) {
        boost::nowide::ifstream in((dir / (name.substr(0, name.find('.')) + ".json")).string());
        job = json::parse(in, nullptr, false);
    }
    if (!job.is_object() || !job.contains("filaments")) {
        show_error(plater, _L("This print's file is no longer kept. Open the project and send it again."));
        return;
    }
    // The spools are chosen afresh for what is loaded now.
    job.erase("picks");
    job.erase("picks_soft");
    job["thumb"] = job.value("history_thumb", std::string());
    open_send_window(job, file);
}

void printed_name_untitled_project(Plater* plater, const fs::path& file)
{
    if (plater != nullptr && plater->get_project_name() == _L("Untitled") && !file.stem().empty())
        plater->set_project_name(from_u8(file.stem().string()));
}

namespace {
fs::path last_plate_file() { return fs::path(data_dir()) / "printed" / "last-plate.3mf"; }
fs::path last_plate_note() { return fs::path(data_dir()) / "printed" / "last-plate.json"; }
} // namespace

void printed_keep_last_plate(Plater* plater)
{
    boost::system::error_code ec;
    const fs::path file = last_plate_file();
    fs::remove(file, ec);
    fs::remove(last_plate_note(), ec);
    if (plater == nullptr || plater->model().objects.empty() || plater->only_gcode_mode() || plater->using_exported_file())
        return;
    fs::create_directories(file.parent_path(), ec);
    try {
        // Silence: written aside, so the project is not taken to be saved as this file.
        if (plater->export_3mf(file, SaveStrategy::Silence | SaveStrategy::Zip64) < 0) {
            fs::remove(file, ec);
            return;
        }
        boost::nowide::ofstream note(last_plate_note().string(), std::ios::trunc);
        note << nlohmann::json{{"name", into_u8(plater->get_project_name())}}.dump();
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed: could not keep the plate: " << e.what();
        fs::remove(file, ec);
    }
}

bool printed_restore_last_plate(Plater* plater)
{
    boost::system::error_code ec;
    const fs::path file = last_plate_file();
    if (plater == nullptr || !plater->model().objects.empty() || !fs::is_regular_file(file, ec))
        return false;
    std::string name;
    {
        boost::nowide::ifstream note(last_plate_note().string());
        const nlohmann::json    kept = nlohmann::json::parse(note, nullptr, false);
        if (kept.is_object())
            name = kept.value("name", std::string());
    }
    std::vector<size_t> added;
    try {
        added = plater->load_files({file}, LoadStrategy::LoadModel);
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed: could not bring the plate back: " << e.what();
    }
    // Once only: a plate that will not load must not be tried at every start.
    fs::remove(file, ec);
    fs::remove(last_plate_note(), ec);
    if (added.empty())
        return false;
    plater->set_project_name(name.empty() ? _L("Untitled") : from_u8(name));
    return true;
}

} // namespace GUI
} // namespace Slic3r
