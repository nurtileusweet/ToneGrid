#include "ic_database.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "json.hpp"

namespace tonegrid::ui {

namespace {

std::vector<IcSpec> g_ic_specs;

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

void populate_fallback_specs() {
    g_ic_specs.clear();
    const std::vector<IcPinInfo> dual_pins = {
        {1, "OUT A", "output_a", "Channel A Output"},
        {2, "IN- A", "in_neg_a", "Channel A Inverting Input"},
        {3, "IN+ A", "in_pos_a", "Channel A Non-Inverting Input"},
        {4, "V- / GND", "v_neg", "Negative Supply / Ground"},
        {5, "IN+ B", "in_pos_b", "Channel B Non-Inverting Input"},
        {6, "IN- B", "in_neg_b", "Channel B Inverting Input"},
        {7, "OUT B", "output_b", "Channel B Output"},
        {8, "V+ / VCC", "v_pos", "Positive Supply (+9V)"},
    };
    const std::vector<IcPinInfo> single_pins = {
        {1, "COMP 1", "nc", "Compensation / Offset Null 1"},
        {2, "IN-", "in_neg_a", "Inverting Input"},
        {3, "IN+", "in_pos_a", "Non-Inverting Input"},
        {4, "V- / GND", "v_neg", "Negative Supply / Ground"},
        {5, "NC", "nc", "No Connection / Offset Null 2"},
        {6, "OUT", "output_a", "Op-Amp Output"},
        {7, "V+ / VCC", "v_pos", "Positive Supply (+9V)"},
        {8, "COMP 2", "nc", "Compensation / NC"},
    };
    const std::vector<IcPinInfo> lm386_pins = {
        {1, "GAIN 1", "gain_1", "Internal Gain Set (open=20x, cap to Pin 8=200x)"},
        {2, "IN-", "in_neg_a", "Inverting Input"},
        {3, "IN+", "in_pos_a", "Non-Inverting Audio Input (50k to GND)"},
        {4, "GND", "v_neg", "Ground (0V)"},
        {5, "VOUT", "output_a", "Power Speaker Output"},
        {6, "VS (+9V)", "v_pos", "Positive Supply (+4V..+12V)"},
        {7, "BYPASS", "nc", "Decoupling Bypass"},
        {8, "GAIN 8", "gain_8", "Internal Gain Set"},
    };

    g_ic_specs.push_back({"TL072", "Dual JFET Op-Amp", "DIP-8", "Low-noise JFET dual op-amp", 2e5, 1.5, 1e12, 50.0, dual_pins});
    g_ic_specs.push_back({"JRC4558", "Dual Bipolar Op-Amp", "DIP-8", "Classic TS808 dual op-amp", 1e5, 1.2, 5e6, 75.0, dual_pins});
    g_ic_specs.push_back({"NE5532", "Dual Low-Noise Op-Amp", "DIP-8", "High-drive studio dual op-amp", 1e5, 1.4, 3e5, 30.0, dual_pins});
    g_ic_specs.push_back({"LM741", "Single Classic Op-Amp", "DIP-8", "Classic single op-amp", 2e5, 1.5, 2e6, 75.0, single_pins});
    g_ic_specs.push_back({"LM308", "Single Precision Op-Amp", "DIP-8", "ProCo Rat single op-amp", 3e5, 1.3, 4e7, 80.0, single_pins});
    g_ic_specs.push_back({"LM386", "Low-Voltage Power Amp", "DIP-8", "9V audio power amplifier IC", 20.0, 0.8, 5e4, 8.0, lm386_pins});
}

} // namespace

void load_ic_database(const char* assets_dir) {
    populate_fallback_specs();
    if (assets_dir == nullptr) {
        return;
    }

    const std::filesystem::path db_path = std::filesystem::path(assets_dir) / "components_db.json";
    std::ifstream ifs(db_path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        return;
    }

    try {
        nlohmann::json root;
        ifs >> root;
        if (!root.contains("ics") || !root["ics"].is_array()) {
            return;
        }
        std::vector<IcSpec> loaded;
        for (const auto& j : root["ics"]) {
            if (!j.is_object()) continue;
            IcSpec spec;
            spec.model = j.value("model", "");
            spec.category = j.value("category", "DIP-8 IC");
            spec.package = j.value("package", "DIP-8");
            spec.description = j.value("description", "");
            spec.open_loop_gain = j.value("open_loop_gain", 1.0e5);
            spec.rail_headroom_v = j.value("rail_headroom_v", 1.5);
            spec.input_impedance_ohm = j.value("input_impedance_ohm", 1.0e9);
            spec.output_impedance_ohm = j.value("output_impedance_ohm", 50.0);
            if (j.contains("pins") && j["pins"].is_array()) {
                for (const auto& pj : j["pins"]) {
                    spec.pins.push_back(IcPinInfo{
                        .number = pj.value("number", 0),
                        .name = pj.value("name", ""),
                        .role = pj.value("role", ""),
                        .description = pj.value("description", ""),
                    });
                }
            }
            if (!spec.model.empty()) {
                loaded.push_back(std::move(spec));
            }
        }
        if (!loaded.empty()) {
            g_ic_specs = std::move(loaded);
        }
    } catch (...) {
        // Keep fallback specs on JSON error
    }
}

const std::vector<IcSpec>& ic_database() {
    if (g_ic_specs.empty()) {
        populate_fallback_specs();
    }
    return g_ic_specs;
}

const IcSpec* find_ic_spec(std::string_view model) {
    const auto& db = ic_database();
    const std::string low = to_lower_ascii(model);
    for (const auto& spec : db) {
        if (to_lower_ascii(spec.model) == low) {
            return &spec;
        }
    }
    return nullptr;
}

std::string describe_ic_pin(std::string_view model, std::string_view pin_name) {
    const IcSpec* spec = find_ic_spec(model);
    if (spec != nullptr) {
        // Direct pin number match ("1".."8")
        char* end = nullptr;
        const std::string pstr(pin_name);
        const long num = std::strtol(pstr.c_str(), &end, 10);
        if (end != pstr.c_str() && *end == '\0' && num >= 1 && num <= 8) {
            for (const auto& p : spec->pins) {
                if (p.number == static_cast<int>(num)) {
                    return "Pin " + std::to_string(p.number) + ": " + p.name + " \xE2\x80\x94 " + p.description;
                }
            }
        }
        // Logical pin name match ("in_pos", "in_neg", "out", "vcc", "vee")
        const std::string low_p = to_lower_ascii(pin_name);
        for (const auto& p : spec->pins) {
            if ((low_p == "in_pos" && p.role == "in_pos_a") ||
                (low_p == "in_neg" && p.role == "in_neg_a") ||
                (low_p == "out" && p.role == "output_a") ||
                (low_p == "vcc" && p.role == "v_pos") ||
                (low_p == "vee" && p.role == "v_neg")) {
                return "Pin " + std::to_string(p.number) + " (" + p.name + ") \xE2\x80\x94 " + p.description;
            }
        }
    }
    return "Pin '" + std::string(pin_name) + "'";
}

} // namespace tonegrid::ui
