#include "PrintedEasy.hpp"
#include "GLCanvas3D.hpp"

#include "GUI_App.hpp"
#include "MainFrame.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "PrintedHub.hpp"
#include "PrintedSend.hpp"
#include "Tab.hpp"

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"

#include <boost/algorithm/string/case_conv.hpp>
#include <boost/log/trivial.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <cstdlib>
#include <exception>
#include <vector>

namespace Slic3r {
namespace GUI {

using json = nlohmann::json;

namespace {

// The panel's answers are kept with the app's other settings.
std::string kept(const char* key, const char* fallback)
{
    const std::string v = wxGetApp().app_config->get(std::string("printed_easy_") + key);
    return v.empty() ? std::string(fallback) : v;
}
void keep(const char* key, const std::string& value) { wxGetApp().app_config->set(std::string("printed_easy_") + key, value); }

Plater* plater() { return wxGetApp().mainframe != nullptr ? wxGetApp().plater() : nullptr; }

// A kept answer, or the middle choice when it is not one of this question's (an older build's word).
std::string answer_to(const char* key, const char* a, const char* c)
{
    const std::string v = kept(key, "balanced");
    return v == a || v == c ? v : std::string("balanced");
}

// The quality preset for "how should it look" and "how fast do you need it". The presets are
// named by layer height and kind ("0.20mm Standard @BBL X2D"): thinner layers look better and
// take longer, and at the same height "High Quality" is the slower, cleaner one.
std::string quality_for(const std::string& look, const std::string& speed)
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    std::vector<std::string> names;
    for (size_t i = 0; i < bundle.prints.size(); ++i) {
        const Preset& preset = bundle.prints.preset(i);
        if (preset.is_visible && preset.is_compatible && !preset.is_default)
            names.push_back(preset.name);
    }
    auto find = [&names](const char* height, const char* kind) {
        for (const std::string& n : names)
            if (n.rfind(height, 0) == 0 && n.find(kind) != std::string::npos)
                return n;
        return std::string();
    };
    std::string name;
    if (look == "test")
        name = find("0.24mm", "Standard");
    else if (look == "perfect") {
        name = speed == "fast" ? find("0.16mm", "Standard") : speed == "norush" ? find("0.12mm", "") : find("0.16mm", "High Quality");
        if (name.empty())
            name = find("0.16mm", "");
        if (name.empty())
            name = find("0.12mm", "");
    } else if (speed == "norush")
        name = find("0.20mm", "High Quality");
    if (name.empty())
        name = find("0.20mm", "Standard");
    if (name.empty())
        name = find("0.20mm", "");
    if (!name.empty() || names.empty())
        return name;

    // Another nozzle or printer, with other layer heights (a 0.6 nozzle has 0.18, 0.24, 0.30):
    // go by where the preset sits between this printer's thinnest and thickest layers.
    std::vector<std::pair<double, std::string>> by_height;
    for (const std::string& n : names) {
        const double h = std::atof(n.c_str());
        if (h > 0)
            by_height.emplace_back(h, n);
    }
    if (by_height.empty())
        return std::string();
    std::stable_sort(by_height.begin(), by_height.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t last = by_height.size() - 1;
    if (look == "test")
        return by_height[last].second;
    if (look == "perfect")
        return by_height[speed == "fast" && last > 0 ? 1 : 0].second;
    return by_height[speed == "fast" ? last : (last + 1) / 2].second;
}

// Puts the answers into the slicer: the quality preset fresh from its file, then
// strength and supports laid over it.
void apply(bool pick_quality = true)
{
    Plater* p   = plater();
    Tab*    tab = wxGetApp().get_tab(Preset::TYPE_PRINT);
    if (p == nullptr || tab == nullptr || p->is_background_process_slicing())
        return;
    PresetBundle& bundle = *wxGetApp().preset_bundle;

    // Drop the last answers' changes first, so switching quality never asks about them.
    bundle.prints.discard_current_changes();
    const std::string quality = quality_for(answer_to("look", "test", "perfect"), answer_to("speed", "fast", "norush"));
    if (pick_quality && !quality.empty() && quality != bundle.prints.get_selected_preset_name())
        tab->select_preset(quality);

    DynamicPrintConfig& cfg   = bundle.prints.get_edited_preset().config;
    const std::string   strong = answer_to("strong", "display", "extra");
    if (strong == "display") {
        cfg.set_key_value("wall_loops", new ConfigOptionInt(2));
        cfg.set_key_value("sparse_infill_density", new ConfigOptionPercent(10));
    } else if (strong == "extra") {
        cfg.set_key_value("wall_loops", new ConfigOptionInt(4));
        cfg.set_key_value("sparse_infill_density", new ConfigOptionPercent(30));
    }
    const bool supports = kept("supports", "off") == "auto";
    cfg.set_key_value("enable_support", new ConfigOptionBool(supports));
    if (supports)
        cfg.set_key_value("support_type", new ConfigOptionEnum<SupportType>(stTreeAuto));
    tab->update_dirty();
    tab->reload_config();
    p->on_config_change(bundle.full_config());
    p->update();
}

// A filament preset for the material on a spool ("PLA"): a plain one if there is one.
std::string filament_for(const std::string& material)
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    std::string   first;
    for (size_t i = 0; i < bundle.filaments.size(); ++i) {
        const Preset& preset = bundle.filaments.preset(i);
        if (!preset.is_visible || !preset.is_compatible || preset.is_default)
            continue;
        const auto* type = preset.config.option<ConfigOptionStrings>("filament_type");
        if (type == nullptr || type->values.empty() || type->values[0] != material)
            continue;
        if (preset.name.find("Basic") != std::string::npos || preset.name.find("Generic") != std::string::npos)
            return preset.name;
        if (first.empty())
            first = preset.name;
    }
    return first;
}

const char* plate_name(BedType type)
{
    switch (type) {
    case btPC:        return "Cool Plate";
    case btPCT:       return "Textured Cool Plate";
    case btEP:        return "Engineering Plate";
    case btPEI:       return "Smooth PEI Plate";
    case btPTE:       return "Textured PEI Plate";
    case btSuperTack: return "Cool Plate SuperTack";
    default:          return "";
    }
}

void tell_panel()
{
    json    state = {{"type", "easy"}, {"on", printed_easy_on()}, {"strong", answer_to("strong", "display", "extra")}, {"look", answer_to("look", "test", "perfect")},
                     {"speed", answer_to("speed", "fast", "norush")},
                     {"supports", kept("supports", "off")}, {"spool", printed_easy_spool()}};
    Plater* p = plater();
    if (p != nullptr) {
        const json plate = printed_plate_json(p);
        state["plate"]   = plate.value("build_plate", std::string());
        // The plates this printer takes and the printers set up in the slicer, for the two lists.
        state["plates"] = json::array();
        for (BedType type : p->sidebar().get_cur_combox_bed_types())
            if (*plate_name(type) != 0)
                state["plates"].push_back(plate_name(type));
        if (PartPlate* current = p->get_partplate_list().get_curr_plate(); current != nullptr && *plate_name(current->get_bed_type(true)) != 0)
            state["plate"] = plate_name(current->get_bed_type(true));
        PresetBundle& bundle = *wxGetApp().preset_bundle;
        state["printers"] = json::array();
        for (size_t i = 0; i < bundle.printers.size(); ++i) {
            const Preset& preset = bundle.printers.preset(i);
            if (preset.is_visible && !preset.is_default)
                state["printers"].push_back(preset.name);
        }
        state["printer"] = bundle.printers.get_selected_preset_name();
        state["objects"] = plate.value("objects", 0);
        state["sliced"]  = plate.value("sliced", false);
        state["view"]    = p->is_preview_shown() ? "sliced" : "model";
        state["slicing"] = plate.value("slicing", false);
        state["wrong_printer"] = printed_wrong_printer(p);
        state["made_for"]      = plate.value("printer_model", std::string());
        state["seconds"] = plate.value("seconds", 0);
        state["grams"]   = plate.value("grams", 0.0);
        if (plate.contains("filaments") && plate["filaments"].is_array() && !plate["filaments"].empty())
            state["filament_type"] = plate["filaments"][0].value("type", std::string());
        if (GLCanvas3D* canvas = p->get_preview_canvas3D(); canvas != nullptr && plate.value("sliced", false)) {
            state["layers"] = static_cast<int>(canvas->get_gcode_viewer().get_layers_count());
            const libvgcode::EViewType type = canvas->get_gcode_view_type();
            state["colour_by"] = type == libvgcode::EViewType::ColorPrint ? "filament" : type == libvgcode::EViewType::FeatureType ? "part" :
                                 type == libvgcode::EViewType::Speed ? "speed" : "other";
            // Cost: grams at the filament's price per kilogram, when the profile carries one.
            const DynamicPrintConfig full  = wxGetApp().preset_bundle->full_config();
            const auto*              price = full.option<ConfigOptionFloats>("filament_cost");
            if (price != nullptr && !price->values.empty())
                state["cost"] = plate.value("grams", 0.0) * price->values[0] / 1000.0;
        }
    }
    PrintedHub::get().tell_pages(state);
}

} // namespace

bool printed_easy_on() { return wxGetApp().app_config->get("printed_easy") != "0"; }

void printed_set_easy(bool on)
{
    wxGetApp().app_config->set("printed_easy", on ? "1" : "0");
    Plater* p = plater();
    if (p != nullptr)
        p->sidebar().set_easy_mode(on);
    if (on)
        apply();
    tell_panel();
}

namespace {
// The build plate chosen before a change of printer: the slicer's plate list is per printer and
// a switch can land on another plate without anyone choosing it.
BedType plate_before_switch = btDefault;
}

// Each printer keeps the build plate last used with it (Ian has a textured plate on the X2D and a smooth one on the K2),
// saved by the slicer's printer model.
static std::string printer_model_now()
{
    const Preset& printer = wxGetApp().preset_bundle->printers.get_edited_preset();
    const auto*   model   = printer.config.option<ConfigOptionString>("printer_model");
    return model != nullptr ? model->value : std::string();
}

void printed_easy_before_switch()
{
    plate_before_switch = btDefault;
    if (Plater* p = plater(); p != nullptr)
        if (PartPlate* current = p->get_partplate_list().get_curr_plate(); current != nullptr)
            plate_before_switch = current->get_bed_type(true);
    if (const std::string model = printer_model_now(); !model.empty() && plate_before_switch != btDefault && *plate_name(plate_before_switch) != 0)
        wxGetApp().app_config->set("printed_plate_" + model, plate_name(plate_before_switch));
    if (!printed_easy_on())
        return;
    Tab* tab = wxGetApp().get_tab(Preset::TYPE_PRINT);
    wxGetApp().preset_bundle->prints.discard_current_changes();
    if (tab != nullptr) {
        tab->update_dirty();
        tab->reload_config();
    }
}

void printed_easy_after_switch(bool keep_quality)
{   // The new printer gets the plate last used with it; one never used before keeps the plate chosen before the switch
    // (if it takes it).
    const std::string kept = keep_quality ? std::string() : wxGetApp().app_config->get("printed_plate_" + printer_model_now());
    if (!kept.empty())
        printed_set_build_plate(kept);
    else if (!keep_quality && plate_before_switch != btDefault && *plate_name(plate_before_switch) != 0)
        if (Plater* p = plater(); p != nullptr)
            if (PartPlate* current = p->get_partplate_list().get_curr_plate(); current != nullptr && current->get_bed_type(true) != plate_before_switch)
                printed_set_build_plate(plate_name(plate_before_switch));

    if (printed_easy_on())
        apply(!keep_quality);
    tell_panel();
}

void printed_drop_file_filaments()
{
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    for (size_t i = 0; i < bundle.filament_presets.size(); ++i) {
        const Preset* preset = bundle.filaments.find_preset(bundle.filament_presets[i], false);
        if (preset != nullptr && !preset->is_project_embedded && !preset->is_external)
            continue;
        const auto*       type = preset != nullptr ? preset->config.option<ConfigOptionStrings>("filament_type") : nullptr;
        std::string       pick = type != nullptr && !type->values.empty() ? filament_for(type->values[0]) : std::string();
        if (pick.empty())
            pick = filament_for("PLA");
        if (!pick.empty())
            printed_set_filament(static_cast<int>(i), pick);
    }
}

bool printed_easy_sport() { return printed_easy_on() && answer_to("speed", "fast", "norush") == "fast"; }

int printed_easy_spool()
{
    const std::string v = wxGetApp().app_config->get("printed_easy_spool");
    if (v == "254" || v == "255")
        return std::stoi(v);
    return v.size() == 1 && v[0] >= '0' && v[0] <= '3' ? v[0] - '0' : -1;
}

void printed_easy_forget_spool() { keep("spool", ""); }

std::string printed_set_build_plate(const std::string& wanted)
{
    const std::string want     = boost::algorithm::to_lower_copy(wanted);
    const bool        textured = want.find("textur") != std::string::npos;
    BedType           type     = btCount;
    if (want.find("supertack") != std::string::npos || want.find("super tack") != std::string::npos)
        type = btSuperTack;
    else if (want.find("cool") != std::string::npos)
        type = textured ? btPCT : btPC;
    else if (want.find("engineering") != std::string::npos)
        type = btEP;
    else if (want.find("pei") != std::string::npos || want.find("smooth") != std::string::npos || want.find("high temp") != std::string::npos || textured)
        type = textured ? btPTE : btPEI;
    if (type == btCount)
        return "Name the build plate: Textured PEI, Smooth PEI, Cool Plate, Textured Cool Plate, Engineering Plate or Cool Plate SuperTack.";
    Plater* p = plater();
    if (p == nullptr)
        return "PRINT3D is busy with something on screen. Try again in a moment.";
    // Exactly what choosing the plate beside the printer in Prepare does: pick it in that
    // list and let the list's own handler do the rest, so the choice is saved the way the
    // slicer expects to read it back.
    p->sidebar().set_bed_type_accord_combox(type);
    PartPlate* plate = p->get_partplate_list().get_curr_plate();
    if (plate == nullptr || plate->get_bed_type(true) != type)
        return "This printer does not take that build plate.";
    p->update();
    return {};
}

std::string printed_set_filament(int number, const std::string& preset_name)
{
    Plater* p   = plater();
    Tab*    tab = wxGetApp().get_tab(Preset::TYPE_FILAMENT);
    if (p == nullptr || tab == nullptr)
        return "PRINT3D is busy with something on screen. Try again in a moment.";
    PresetBundle& bundle = *wxGetApp().preset_bundle;
    if (number < 0 || number >= static_cast<int>(bundle.filament_presets.size()))
        return "This project has " + std::to_string(bundle.filament_presets.size()) + " filament(s); count from 0.";
    if (bundle.filament_presets[static_cast<size_t>(number)] == preset_name)
        return {};
    // What picking a filament in Prepare's Filament list does.
    bundle.set_filament_preset(static_cast<size_t>(number), preset_name);
    p->update_project_dirty_from_presets();
    bundle.export_selections(*wxGetApp().app_config);
    p->sidebar().update_dynamic_filament_list();
    p->on_filament_change(static_cast<size_t>(number));
    if (bundle.filament_presets.size() <= 1)
        tab->select_preset(preset_name);
    p->on_config_change(bundle.full_config());
    p->sidebar().update_all_preset_comboboxes();
    return {};
}

namespace {
// On a printer with two nozzles, slices a filament for the nozzle its spool feeds (1 left,
// 2 right). What "Filament grouping > Custom" does in Prepare, for every plate.
void print_from_nozzle(size_t number, int nozzle)
{
    Plater* p = plater();
    if (p == nullptr)
        return;
    const PresetBundle& bundle  = *wxGetApp().preset_bundle;
    const auto*         nozzles = bundle.printers.get_edited_preset().config.option<ConfigOptionFloats>("nozzle_diameter");
    if (nozzles == nullptr || nozzles->values.size() < 2)
        return;
    const size_t   count  = bundle.filament_presets.size();
    PartPlateList& plates = p->get_partplate_list();
    bool           changed = false;
    for (int i = 0; i < plates.get_plate_count(); ++i) {
        PartPlate* plate = plates.get_plate(i);
        if (plate == nullptr)
            continue;
        std::vector<int> maps = plate->get_real_filament_maps(bundle.project_config);
        const bool       was_manual = plate->get_filament_map_mode() == fmmManual;
        std::vector<int> wanted = maps;
        wanted.resize(count, 1);
        if (number < wanted.size())
            wanted[number] = nozzle;
        if (was_manual && wanted == maps)
            continue;
        plate->set_filament_map_mode(fmmManual);
        plate->set_filament_maps(wanted);
        plate->update_slice_result_valid_state(false);
        changed = true;
    }
    if (changed) {
        p->set_plater_dirty(true);
        p->update();
    }
}

// Shows a filament in the colour of the spool it will print from: the model, the sliced view
// and the plate picture all draw from this. What the colour box beside a filament does.
void set_filament_colour(size_t number, std::string colour)
{
    Plater* p = plater();
    if (p == nullptr || colour.empty())
        return;
    if (colour[0] != '#')
        colour = "#" + colour;
    if (colour.size() > 7)
        colour.resize(7); // the printer adds opacity: #RRGGBBAA
    if (colour.size() != 7)
        return;
    DynamicPrintConfig& cfg = wxGetApp().preset_bundle->project_config;
    if (cfg.option("filament_colour") == nullptr)
        return;
    DynamicPrintConfig changed;
    for (const char* key : {"filament_colour", "filament_multi_colour", "filament_colour_type"}) {
        const ConfigOption* now = cfg.option(key);
        if (now == nullptr)
            continue;
        auto* values = static_cast<ConfigOptionStrings*>(now->clone());
        if (number >= values->values.size())
            values->values.resize(number + 1);
        values->values[number] = std::string(key) == "filament_colour_type" ? std::string("1") : colour;
        changed.set_key_value(key, values);
    }
    if (const auto* head = cfg.option<ConfigOptionStrings>("filament_colour"); head != nullptr && number < head->values.size() && head->values[number] == colour)
        return;
    cfg.apply(changed);
    p->on_config_change(changed);
    auto* evt = new wxCommandEvent(EVT_FILAMENT_COLOR_CHANGED);
    evt->SetInt(static_cast<int>(number));
    wxQueueEvent(p, evt);
    p->sidebar().update_all_preset_comboboxes();
}
} // namespace

void printed_easy_message(const json& data)
{
    try {
        const std::string set   = data.value("set", std::string());
        const std::string value = data.contains("value") && data["value"].is_string() ? data["value"].get<std::string>() : std::string();
        if (set == "mode") {
            printed_set_easy(value != "expert");
            return;
        }
        if (set == "printer") {
            // What choosing a printer in Advanced does, minus the question about Auto's own edits.
            Tab* tab = wxGetApp().get_tab(Preset::TYPE_PRINTER);
            Plater* p = plater();
            PresetBundle& bundle = *wxGetApp().preset_bundle;
            if (tab != nullptr && p != nullptr && !value.empty() && bundle.printers.find_preset(value, false) != nullptr &&
                value != bundle.printers.get_selected_preset_name()) {
                printed_easy_before_switch();
                if (tab->select_preset(value))
                    p->on_config_change(bundle.full_config());
                printed_easy_after_switch();
            }
            tell_panel();
            return;
        }
        if (set == "printer_model") {
            // The live printer changed (another one was chosen or set up): prepare for that
            // model, on a 0.4 nozzle, unless Prepare is on that model already.
            Tab*          tab    = wxGetApp().get_tab(Preset::TYPE_PRINTER);
            Plater*       p      = plater();
            PresetBundle& bundle = *wxGetApp().preset_bundle;
            // A sliced file is open: its settings are the file's own and stay. Only whether it can be printed may have changed.
            if (p != nullptr && (p->only_gcode_mode() || p->using_exported_file())) {
                if (wxGetApp().mainframe != nullptr)
                    wxGetApp().mainframe->update_slice_print_status(MainFrame::eEventPlateUpdate);
                tell_panel();
                return;
            }
            // By the model's whole name (PrintedModels.hpp): "k2" is the K2, not the K2 Plus.
            auto is_model = [](const std::string& m, const std::string& key) { const PrintedModel* known = printed_model_named(m); return known != nullptr && key == known->key; };
            const PrintedModel* wanted = printed_model(value);
            const bool          creality = wanted != nullptr && wanted->creality;
            auto model_of = [](const Preset& preset) {
                const auto* opt = preset.config.option<ConfigOptionString>("printer_model");
                std::string m;
                for (const char c : opt != nullptr ? opt->value : std::string())
                    if (c != ' ')
                        m += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return m;
            };
            if (tab != nullptr && p != nullptr && !value.empty() && !p->is_background_process_slicing() &&
                !is_model(model_of(bundle.printers.get_edited_preset()), value)) {
                auto find_pick = [&bundle, &model_of, &is_model, &value](bool visible_only) {
                    for (size_t i = 0; i < bundle.printers.size(); ++i) {
                        const Preset& preset = bundle.printers.preset(i);
                        if (preset.is_system && !preset.is_default && (preset.is_visible || !visible_only) &&
                            preset.name.find("0.4 nozzle") != std::string::npos && is_model(model_of(preset), value))
                            return preset.name;
                    }
                    return std::string();
                };
                std::string pick = find_pick(true);
                // A Creality printer and the slicer never had a Creality printer: Creality's profiles are not
                // loaded at all, so they are switched on by name (their vendor and model, as Creality.json names them).
                const bool k2_new = pick.empty() && find_pick(false).empty() && creality && bundle.vendors.count("Creality") == 0;
                if (pick.empty() && (k2_new || !find_pick(false).empty())) {
                    // The slicer knows this model but it was never switched on (only the first
                    // printer's model is, at setup): switch it on with every nozzle size, and
                    // the same kinds of filament that are on for the printers already here.
                    AppConfig* cfg     = wxGetApp().app_config;
                    auto       vendors = cfg->vendors();
                    std::string vendor_id, model_id;
                    for (const auto& [id, vendor] : bundle.vendors)
                        for (const auto& model : vendor.models) {
                            std::string n;
                            for (const char c : model.name)
                                if (c != ' ')
                                    n += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                            if (model_id.empty() && is_model(n, value)) {
                                vendor_id = id;
                                model_id  = model.id;
                                for (const auto& variant : model.variants)
                                    vendors[id][model.id].insert(variant.name);
                            }
                        }
                    if (model_id.empty() && k2_new) {
                        vendor_id = "Creality";
                        model_id  = wanted->name;
                        std::stringstream sizes(wanted->nozzles);
                        for (std::string v; std::getline(sizes, v, ';');)
                            vendors[vendor_id][model_id].insert(v);
                    }
                    if (!model_id.empty()) {
                        std::map<std::string, std::string> filaments = cfg->has_section(AppConfig::SECTION_FILAMENTS) ?
                            cfg->get_section(AppConfig::SECTION_FILAMENTS) : std::map<std::string, std::string>();
                        std::set<std::string> kinds;
                        for (const auto& [name, on] : filaments)
                            if (const Preset* f = bundle.filaments.find_preset(name, false); f != nullptr && !f->alias.empty())
                                kinds.insert(f->alias);
                        // A Creality's own everyday filaments, named after its family.
                        if (creality)
                            for (const char* f : {"Generic PLA", "Generic PLA Matte", "Generic PLA Silk", "Generic PLA High Speed", "Generic PETG", "Generic ABS", "Generic ASA"})
                                filaments[std::string(f) + " @Creality " + wanted->family + "-all"] = "true";
                        // A Bambu printer: the same kinds of filament as before, in the versions made for
                        // this model ("Bambu PLA Basic @BBL A1M" for the A1 mini).
                        else if (wanted != nullptr) {
                            const std::string printer = std::string(wanted->name) + " 0.4 nozzle";
                            for (size_t i = 0; i < bundle.filaments.size(); ++i) {
                                const Preset& f = bundle.filaments.preset(i);
                                if (!f.is_system || kinds.count(f.alias) == 0)
                                    continue;
                                const auto* fits = f.config.option<ConfigOptionStrings>("compatible_printers");
                                if (fits != nullptr && std::find(fits->values.begin(), fits->values.end(), printer) != fits->values.end())
                                    filaments[f.name] = "true";
                            }
                        }
                        printed_easy_before_switch();
                        if (bundle.apply_vendor_config(vendors, filaments, cfg, true, model_id, "0.4"))
                            wxGetApp().load_current_presets();
                        printed_easy_after_switch();
                        pick.clear();
                    }
                }
                if (!pick.empty()) {
                    printed_easy_before_switch();
                    if (tab->select_preset(pick))
                        p->on_config_change(bundle.full_config());
                    printed_easy_after_switch();
                }
            }
            tell_panel();
            return;
        }
        if (set == "colour_by") {
            Plater* p = plater();
            GLCanvas3D* canvas = p != nullptr ? p->get_preview_canvas3D() : nullptr;
            if (canvas != nullptr) {
                canvas->set_gcode_view_type(value == "part" ? libvgcode::EViewType::FeatureType : value == "speed" ? libvgcode::EViewType::Speed : libvgcode::EViewType::ColorPrint);
                canvas->set_as_dirty();
                canvas->request_extra_frame();
            }
            tell_panel();
            return;
        }
        if (set == "view") {
            // Model = the plate to arrange; Sliced = the layers (slices first if it has to).
            if (wxGetApp().mainframe != nullptr)
                wxGetApp().mainframe->select_tab(wxString(value == "sliced" ? TAB_ID_PREVIEW : TAB_ID_PREPARE));
            tell_panel();
            return;
        }
        if (set == "plate") {
            printed_set_build_plate(value);
        } else if (set == "strong" && (value == "display" || value == "balanced" || value == "extra")) {
            keep("strong", value);
            apply();
        } else if (set == "look" && (value == "test" || value == "balanced" || value == "perfect")) {
            keep("look", value);
            apply();
        } else if (set == "speed" && (value == "fast" || value == "balanced" || value == "norush")) {
            keep("speed", value);
            apply();
        } else if (set == "supports" && (value == "auto" || value == "off")) {
            keep("supports", value);
            apply();
        } else if (set == "spool" && data.contains("value") && data["value"].is_number_integer()) {
            const int n = data["value"].get<int>();
            if ((n >= 0 && n <= 3) || n == 254 || n == 255) {
                keep("spool", std::to_string(n));
                // The right external spool (255) feeds the right nozzle; everything else the left.
                print_from_nozzle(0, n == 255 ? 2 : 1);
                // Slice for the material on that spool.
                const std::string preset = filament_for(data.value("type", std::string()));
                if (!preset.empty())
                    printed_set_filament(0, preset);
                set_filament_colour(0, data.value("color", std::string()));
            }
        }
        tell_panel();
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "printed Easy: " << e.what();
    }
}

} // namespace GUI
} // namespace Slic3r
