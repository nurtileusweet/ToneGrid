#include "tonegrid/dsp/spice/netlist.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <sstream>
#include <unordered_set>

#include "json.hpp"

namespace tonegrid::dsp::spice {

namespace {

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])) != 0) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])) != 0) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

bool is_ground_alias(std::string_view node_name) {
    const std::string lower = to_lower_ascii(trim_ascii(node_name));
    return lower == "0" || lower == "gnd" || lower == "ground";
}

double multiplier_for_suffix(char suffix, bool& recognized) noexcept {
    recognized = true;
    switch (suffix) {
    case 'p':
    case 'P':
        return 1.0e-12;
    case 'n':
    case 'N':
        return 1.0e-9;
    case 'u':
    case 'U':
        return 1.0e-6;
    case 'm':
        return 1.0e-3;
    case 'r':
    case 'R':
        return 1.0;
    case 'k':
    case 'K':
        return 1.0e3;
    case 'M':
        return 1.0e6;
    case 'G':
    case 'g':
        return 1.0e9;
    default:
        recognized = false;
        return 1.0;
    }
}

bool parse_json_value_number(const nlohmann::json& j, double& out_value) {
    if (j.is_number()) {
        out_value = j.get<double>();
        return std::isfinite(out_value);
    }
    if (j.is_string()) {
        return parse_engineering_value(j.get<std::string>(), out_value);
    }
    return false;
}

bool parse_component_type(std::string_view raw, ComponentType& out_type) {
    const std::string lower = to_lower_ascii(trim_ascii(raw));
    if (lower == "r" || lower == "resistor") {
        out_type = ComponentType::Resistor;
        return true;
    }
    if (lower == "c" || lower == "capacitor") {
        out_type = ComponentType::Capacitor;
        return true;
    }
    if (lower == "pot" || lower == "potentiometer") {
        out_type = ComponentType::Potentiometer;
        return true;
    }
    if (lower == "d" || lower == "diode") {
        out_type = ComponentType::Diode;
        return true;
    }
    if (lower == "opamp" || lower == "op_amp" || lower == "u" || lower == "ic") {
        out_type = ComponentType::OpAmp;
        return true;
    }
    if (lower == "bjt" || lower == "npn" || lower == "pnp" || lower == "q") {
        out_type = ComponentType::Bjt;
        return true;
    }
    if (lower == "jfet" || lower == "fet" || lower == "j") {
        out_type = ComponentType::Jfet;
        return true;
    }
    if (lower == "triode" || lower == "tube" || lower == "valve" || lower == "v") {
        out_type = ComponentType::Triode;
        return true;
    }
    return false;
}

BjtParams default_bjt_params(std::string_view model_name, std::string_view raw_type) {
    BjtParams p{};
    p.model = model_name.empty() ? "2N3904" : std::string(model_name);
    const std::string lower_type = to_lower_ascii(trim_ascii(raw_type));
    const std::string lower_model = to_lower_ascii(p.model);
    if (lower_type == "pnp" || lower_model == "2n3906" || lower_model == "ac128" || lower_model == "bc557") {
        p.polarity = BjtPolarity::Pnp;
    }
    if (lower_model == "2n5088" || lower_model == "bc549c") {
        p.beta_f = 400.0;
    } else if (lower_model == "bc108") {
        p.beta_f = 250.0;
    } else if (lower_model == "ac128") {
        p.beta_f = 100.0;
        p.saturation_current = 1.0e-7; // Germanium transistor
    }
    return p;
}

JfetParams default_jfet_params(std::string_view model_name) {
    JfetParams p{};
    p.model = model_name.empty() ? "J201" : std::string(model_name);
    const std::string lower = to_lower_ascii(p.model);
    if (lower == "2n5457") {
        p.pinch_off_voltage = -2.0;
        p.idss = 0.003;
    } else if (lower == "mpf102") {
        p.pinch_off_voltage = -3.0;
        p.idss = 0.006;
    } else {
        // J201 default
        p.pinch_off_voltage = -1.2;
        p.idss = 0.0012;
    }
    return p;
}

TriodeParams default_triode_params(std::string_view model_name) {
    TriodeParams p{};
    p.model = model_name.empty() ? "12AX7" : std::string(model_name);
    const std::string low = to_lower_ascii(trim_ascii(p.model));
    if (low == "12au7" || low == "ecc82") {
        p.mu = 20.0;
        p.ex = 1.3;
        p.kg1 = 1370.0;
        p.kp = 84.0;
        p.kvb = 300.0;
        p.vct = 0.5;
    } else if (low == "12at7" || low == "ecc81") {
        p.mu = 60.0;
        p.ex = 1.35;
        p.kg1 = 460.0;
        p.kp = 300.0;
        p.kvb = 300.0;
        p.vct = 0.5;
    } else if (low == "6n2p" || low == "6n2p-ev") {
        p.mu = 97.5;
        p.ex = 1.4;
        p.kg1 = 1100.0;
        p.kp = 580.0;
        p.kvb = 300.0;
        p.vct = 0.5;
    } else {
        // 12AX7 / ECC83 default (Norman Koren)
        p.mu = 100.0;
        p.ex = 1.4;
        p.kg1 = 1060.0;
        p.kp = 600.0;
        p.kvb = 300.0;
        p.vct = 0.5;
    }
    return p;
}

OpAmpParams default_opamp_params(std::string_view model_name, double supply_voltage) {
    OpAmpParams p{};
    p.model = model_name.empty() ? "TL072" : std::string(model_name);
    const std::string low = to_lower_ascii(trim_ascii(p.model));
    if (low == "lm386") {
        p.open_loop_gain = 20.0; // Internal fixed gain 20x (200x when Pin 1 & 8 linked)
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 0.8);
        p.output_impedance = 8.0;
        p.input_impedance = 50000.0;
        p.is_lm386 = true;
    } else if (low == "lm308") {
        p.open_loop_gain = 3.0e5;
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 1.3);
        p.output_impedance = 80.0;
        p.input_impedance = 4.0e7;
    } else if (low == "lm741") {
        p.open_loop_gain = 2.0e5;
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 1.5);
        p.output_impedance = 75.0;
        p.input_impedance = 2.0e6;
    } else if (low == "jrc4558" || low == "rc4558" || low == "4558") {
        p.open_loop_gain = 1.0e5;
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 1.2);
        p.output_impedance = 75.0;
        p.input_impedance = 5.0e6;
    } else if (low == "ne5532") {
        p.open_loop_gain = 1.0e5;
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 1.4);
        p.output_impedance = 30.0;
        p.input_impedance = 3.0e5;
    } else {
        // TL072 default
        p.open_loop_gain = 2.0e5;
        p.rail_voltage = std::max(1.0, supply_voltage * 0.5 - 1.5);
        p.output_impedance = 50.0;
        p.input_impedance = 1.0e9;
    }
    return p;
}

DiodeParams default_diode_params(std::string_view model_name) {
    const std::string lower = to_lower_ascii(trim_ascii(model_name));
    if (lower == "led" || lower == "red_led") {
        return DiodeParams{.model = std::string(model_name), .saturation_current = 1.0e-18, .ideality_factor = 2.0};
    }
    if (lower == "1n34a" || lower == "germanium" || lower == "ge") {
        return DiodeParams{.model = std::string(model_name), .saturation_current = 2.0e-6, .ideality_factor = 1.3};
    }
    if (lower == "1n4001") {
        return DiodeParams{.model = std::string(model_name), .saturation_current = 1.41e-8, .ideality_factor = 1.98};
    }
    return DiodeParams{
        .model = model_name.empty() ? "1N4148" : std::string(model_name),
        .saturation_current = 2.52e-9,
        .ideality_factor = 1.752,
    };
}

NodeId intern_node(CircuitNetlist& netlist, std::string_view raw_name, std::string& out_error) {
    const std::string trimmed = trim_ascii(raw_name);
    if (trimmed.empty()) {
        out_error = "Node name cannot be empty.";
        return kGroundNodeId;
    }
    if (is_ground_alias(trimmed)) {
        return kGroundNodeId;
    }

    const auto it = netlist.node_name_to_id.find(trimmed);
    if (it != netlist.node_name_to_id.end()) {
        return it->second;
    }

    const auto new_id = static_cast<NodeId>(netlist.nodes.size());
    netlist.nodes.push_back(CircuitNode{
        .id = new_id,
        .name = trimmed,
        .connections = {},
    });
    netlist.node_name_to_id.emplace(trimmed, new_id);
    return new_id;
}

bool extract_node_string(const nlohmann::json& j, std::string& out_name) {
    if (j.is_string()) {
        out_name = trim_ascii(j.get<std::string>());
        return !out_name.empty();
    }
    if (j.is_number_integer()) {
        out_name = std::to_string(j.get<std::int64_t>());
        return true;
    }
    return false;
}

bool parse_pin_list(
    const nlohmann::json& pins_json,
    const std::vector<std::string>& required_names,
    const std::vector<std::string>& optional_names,
    CircuitNetlist& netlist,
    std::vector<PinBinding>& out_pins,
    std::string& out_error) {
    out_pins.clear();

    if (pins_json.is_object()) {
        for (const auto& req : required_names) {
            if (!pins_json.contains(req)) {
                out_error = "Missing required pin '" + req + "'.";
                return false;
            }
            std::string node_str;
            if (!extract_node_string(pins_json.at(req), node_str)) {
                out_error = "Invalid node name for pin '" + req + "'.";
                return false;
            }
            std::string intern_err;
            const NodeId id = intern_node(netlist, node_str, intern_err);
            if (!intern_err.empty()) {
                out_error = intern_err;
                return false;
            }
            out_pins.push_back(PinBinding{.pin_name = req, .node = id});
        }

        for (const auto& opt : optional_names) {
            if (!pins_json.contains(opt)) {
                continue;
            }
            std::string node_str;
            if (!extract_node_string(pins_json.at(opt), node_str)) {
                out_error = "Invalid node name for optional pin '" + opt + "'.";
                return false;
            }
            std::string intern_err;
            const NodeId id = intern_node(netlist, node_str, intern_err);
            if (!intern_err.empty()) {
                out_error = intern_err;
                return false;
            }
            out_pins.push_back(PinBinding{.pin_name = opt, .node = id});
        }
        return true;
    }

    if (pins_json.is_array()) {
        const std::size_t min_count = required_names.size();
        const std::size_t max_count = required_names.size() + optional_names.size();
        if (pins_json.size() < min_count || pins_json.size() > max_count) {
            out_error = "Unexpected pin array length: got " + std::to_string(pins_json.size()) +
                        ", expected " + std::to_string(min_count) + ".." + std::to_string(max_count) + ".";
            return false;
        }
        for (std::size_t i = 0; i < pins_json.size(); ++i) {
            std::string node_str;
            if (!extract_node_string(pins_json.at(i), node_str)) {
                out_error = "Invalid node name at pin index " + std::to_string(i) + ".";
                return false;
            }
            std::string intern_err;
            const NodeId id = intern_node(netlist, node_str, intern_err);
            if (!intern_err.empty()) {
                out_error = intern_err;
                return false;
            }
            const std::string& pin_name =
                (i < required_names.size()) ? required_names[i]
                                            : optional_names[i - required_names.size()];
            out_pins.push_back(PinBinding{.pin_name = pin_name, .node = id});
        }
        return true;
    }

    out_error = "'pins' must be a JSON object or array.";
    return false;
}

} // namespace

std::optional<NodeId> Component::pin_node(std::string_view pin_name) const noexcept {
    for (const auto& pin : pins) {
        if (pin.pin_name == pin_name) {
            return pin.node;
        }
    }
    return std::nullopt;
}

std::optional<NodeId> CircuitNetlist::find_node(std::string_view node_name) const noexcept {
    const std::string trimmed = trim_ascii(node_name);
    if (is_ground_alias(trimmed)) {
        return kGroundNodeId;
    }
    const auto it = node_name_to_id.find(trimmed);
    if (it != node_name_to_id.end()) {
        return it->second;
    }
    return std::nullopt;
}

const Component* CircuitNetlist::find_component(std::string_view component_id) const noexcept {
    for (const auto& c : components) {
        if (c.id == component_id) {
            return &c;
        }
    }
    return nullptr;
}

std::vector<std::size_t> CircuitNetlist::potentiometer_indices() const {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < components.size(); ++i) {
        if (components[i].type == ComponentType::Potentiometer) {
            indices.push_back(i);
        }
    }
    return indices;
}

bool parse_engineering_value(std::string_view text, double& out_value) noexcept {
    std::string s = trim_ascii(text);
    if (s.empty()) {
        return false;
    }

    // Strip optional trailing unit letters like "F", "Hz", "Ohm", "ohm" (after a suffix or number)
    if (s.size() >= 3 && to_lower_ascii(s.substr(s.size() - 3)) == "ohm") {
        s.resize(s.size() - 3);
    } else if (s.size() >= 2 && (s.back() == 'F' || s.back() == 'f')) {
        // e.g. "47nF", "100pF", "1uF"
        const char prev = s[s.size() - 2];
        bool ok_suffix = false;
        (void)multiplier_for_suffix(prev, ok_suffix);
        if (ok_suffix || std::isdigit(static_cast<unsigned char>(prev)) != 0) {
            s.pop_back();
        }
    }

    // Support European/schematic shorthand like "4k7", "2M2", "470R", "2n2"
    std::size_t suffix_pos = std::string::npos;
    char suffix_char = '\0';
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (std::isalpha(static_cast<unsigned char>(c)) != 0 && c != 'e' && c != 'E') {
            bool ok = false;
            (void)multiplier_for_suffix(c, ok);
            if (ok) {
                suffix_pos = i;
                suffix_char = c;
                break;
            }
            return false;
        }
    }

    double mult = 1.0;
    std::string numeric_part = s;
    if (suffix_pos != std::string::npos) {
        bool ok = false;
        mult = multiplier_for_suffix(suffix_char, ok);
        if (!ok) {
            return false;
        }
        const std::string before = s.substr(0, suffix_pos);
        const std::string after = s.substr(suffix_pos + 1);
        if (before.empty()) {
            return false;
        }
        if (after.empty()) {
            numeric_part = before;
        } else {
            // Ensure remaining characters are digits (e.g. "4k7" -> "4.7")
            for (unsigned char c : after) {
                if (std::isdigit(c) == 0) {
                    return false;
                }
            }
            numeric_part = before + "." + after;
        }
    }

    char* end_ptr = nullptr;
    const double base = std::strtod(numeric_part.c_str(), &end_ptr);
    if (end_ptr == numeric_part.c_str() || *end_ptr != '\0') {
        return false;
    }

    const double result = base * mult;
    if (!std::isfinite(result)) {
        return false;
    }
    out_value = result;
    return true;
    } catch (const std::exception& ex) {
        out_netlist = CircuitNetlist{};
        out_error = std::string("Invalid netlist JSON: ") + ex.what();
        return false;
    }
}

bool parse_netlist_json(
    std::string_view json_text,
    CircuitNetlist& out_netlist,
    std::string& out_error) {
    out_netlist = CircuitNetlist{};
    out_error.clear();

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(json_text.begin(), json_text.end());
    } catch (const std::exception& ex) {
        out_error = std::string("JSON parse error: ") + ex.what();
        return false;
    }

    try {

    if (!root.is_object()) {
        out_error = "Netlist root must be a JSON object.";
        return false;
    }

    // Initialize canonical ground node at index 0.
    out_netlist.nodes.push_back(CircuitNode{
        .id = kGroundNodeId,
        .name = "0",
        .connections = {},
    });
    out_netlist.node_name_to_id.emplace("0", kGroundNodeId);

    if (root.contains("format_version")) {
        if (!root.at("format_version").is_number_integer()) {
            out_error = "'format_version' must be an integer.";
            return false;
        }
        out_netlist.format_version = root.at("format_version").get<int>();
        if (out_netlist.format_version != 1) {
            out_error = "Unsupported netlist format_version: " +
                        std::to_string(out_netlist.format_version);
            return false;
        }
    }

    if (root.contains("name") && root.at("name").is_string()) {
        out_netlist.name = root.at("name").get<std::string>();
    } else {
        out_netlist.name = "Untitled Circuit";
    }

    if (root.contains("supply_voltage")) {
        double vcc = 9.0;
        if (!parse_json_value_number(root.at("supply_voltage"), vcc) || vcc <= 0.0) {
            out_error = "'supply_voltage' must be a positive number.";
            return false;
        }
        out_netlist.supply_voltage = vcc;
    }

    // Input and output nodes are required for an audio circuit.
    if (!root.contains("input_node") || !root.contains("output_node")) {
        out_error = "Netlist must specify both 'input_node' and 'output_node'.";
        return false;
    }

    std::string input_node_str;
    std::string output_node_str;
    if (!extract_node_string(root.at("input_node"), input_node_str) ||
        !extract_node_string(root.at("output_node"), output_node_str)) {
        out_error = "'input_node' and 'output_node' must be valid node names.";
        return false;
    }

    std::string intern_err;
    out_netlist.input_node = intern_node(out_netlist, input_node_str, intern_err);
    if (!intern_err.empty()) {
        out_error = intern_err;
        return false;
    }
    out_netlist.output_node = intern_node(out_netlist, output_node_str, intern_err);
    if (!intern_err.empty()) {
        out_error = intern_err;
        return false;
    }
    if (out_netlist.input_node == kGroundNodeId) {
        out_error = "'input_node' cannot be ground ('0').";
        return false;
    }
    if (out_netlist.output_node == kGroundNodeId) {
        out_error = "'output_node' cannot be ground ('0').";
        return false;
    }

    if (!root.contains("components") || !root.at("components").is_array() ||
        root.at("components").empty()) {
        out_error = "Netlist must contain a non-empty 'components' array.";
        return false;
    }

    std::unordered_set<std::string> seen_ids;
    const auto& comps_json = root.at("components");
    out_netlist.components.reserve(comps_json.size());

    for (std::size_t idx = 0; idx < comps_json.size(); ++idx) {
        const auto& cj = comps_json.at(idx);
        if (!cj.is_object()) {
            out_error = "Component at index " + std::to_string(idx) + " must be a JSON object.";
            return false;
        }

        if (!cj.contains("id") || !cj.at("id").is_string()) {
            out_error = "Component at index " + std::to_string(idx) + " is missing string 'id'.";
            return false;
        }
        const std::string comp_id = trim_ascii(cj.at("id").get<std::string>());
        if (comp_id.empty()) {
            out_error = "Component at index " + std::to_string(idx) + " has empty 'id'.";
            return false;
        }
        if (!seen_ids.insert(comp_id).second) {
            out_error = "Duplicate component id: '" + comp_id + "'.";
            return false;
        }

        if (!cj.contains("type") || !cj.at("type").is_string()) {
            out_error = "Component '" + comp_id + "' is missing string 'type'.";
            return false;
        }

        Component comp{};
        comp.id = comp_id;
        if (!parse_component_type(cj.at("type").get<std::string>(), comp.type)) {
            out_error = "Component '" + comp_id + "' has unsupported type '" +
                        cj.at("type").get<std::string>() + "'.";
            return false;
        }

        if (!cj.contains("pins")) {
            out_error = "Component '" + comp_id + "' is missing 'pins'.";
            return false;
        }

        std::string pin_err;
        switch (comp.type) {
        case ComponentType::Resistor: {
            if (!cj.contains("value") || !parse_json_value_number(cj.at("value"), comp.value) ||
                comp.value <= 0.0) {
                out_error = "Resistor '" + comp_id + "' requires a positive 'value' in Ohms.";
                return false;
            }
            if (!parse_pin_list(cj.at("pins"), {"a", "b"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "Resistor '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        case ComponentType::Capacitor: {
            if (!cj.contains("value") || !parse_json_value_number(cj.at("value"), comp.value) ||
                comp.value <= 0.0) {
                out_error = "Capacitor '" + comp_id + "' requires a positive 'value' in Farads.";
                return false;
            }
            if (!parse_pin_list(cj.at("pins"), {"a", "b"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "Capacitor '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        case ComponentType::Potentiometer: {
            if (!cj.contains("value") || !parse_json_value_number(cj.at("value"), comp.value) ||
                comp.value <= 0.0) {
                out_error = "Potentiometer '" + comp_id + "' requires a positive 'value' in Ohms.";
                return false;
            }
            if (!parse_pin_list(
                    cj.at("pins"), {"cw", "wiper", "ccw"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "Potentiometer '" + comp_id + "': " + pin_err;
                return false;
            }
            comp.pot.label = (cj.contains("label") && cj.at("label").is_string() &&
                              !trim_ascii(cj.at("label").get<std::string>()).empty())
                                 ? trim_ascii(cj.at("label").get<std::string>())
                                 : comp_id;
            if (cj.contains("taper") && cj.at("taper").is_string()) {
                const std::string taper_str = to_lower_ascii(trim_ascii(cj.at("taper").get<std::string>()));
                if (taper_str == "log" || taper_str == "audio" || taper_str == "logarithmic") {
                    comp.pot.taper = PotTaper::Logarithmic;
                } else if (taper_str == "lin" || taper_str == "linear") {
                    comp.pot.taper = PotTaper::Linear;
                } else {
                    out_error = "Potentiometer '" + comp_id + "' has invalid taper '" +
                                cj.at("taper").get<std::string>() + "'.";
                    return false;
                }
            }
            if (cj.contains("position")) {
                double pos = 0.5;
                if (!parse_json_value_number(cj.at("position"), pos)) {
                    out_error = "Potentiometer '" + comp_id + "' has invalid 'position'.";
                    return false;
                }
                comp.pot.position = std::clamp(pos, 0.0, 1.0);
            }
            break;
        }
        case ComponentType::Diode: {
            std::string model = "1N4148";
            if (cj.contains("model") && cj.at("model").is_string()) {
                model = trim_ascii(cj.at("model").get<std::string>());
            }
            comp.diode = default_diode_params(model);
            if (cj.contains("is")) {
                double is_val = 0.0;
                if (!parse_json_value_number(cj.at("is"), is_val) || is_val <= 0.0) {
                    out_error = "Diode '" + comp_id + "' has invalid saturation current 'is'.";
                    return false;
                }
                comp.diode.saturation_current = is_val;
            }
            if (cj.contains("n")) {
                double n_val = 0.0;
                if (!parse_json_value_number(cj.at("n"), n_val) || n_val <= 0.0) {
                    out_error = "Diode '" + comp_id + "' has invalid ideality factor 'n'.";
                    return false;
                }
                comp.diode.ideality_factor = n_val;
            }
            if (!parse_pin_list(
                    cj.at("pins"), {"anode", "cathode"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "Diode '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        case ComponentType::OpAmp: {
            std::string model = "TL072";
            if (cj.contains("model") && cj.at("model").is_string()) {
                model = trim_ascii(cj.at("model").get<std::string>());
            }
            comp.opamp = default_opamp_params(model, out_netlist.supply_voltage);
            bool explicit_gain = false;
            if (cj.contains("gain")) {
                double g = 0.0;
                if (!parse_json_value_number(cj.at("gain"), g) || g <= 0.0) {
                    out_error = "OpAmp '" + comp_id + "' has invalid 'gain'.";
                    return false;
                }
                comp.opamp.open_loop_gain = g;
                explicit_gain = true;
            }
            if (cj.contains("rail_voltage")) {
                double rv = 0.0;
                if (!parse_json_value_number(cj.at("rail_voltage"), rv) || rv <= 0.0) {
                    out_error = "OpAmp '" + comp_id + "' has invalid 'rail_voltage'.";
                    return false;
                }
                comp.opamp.rail_voltage = rv;
            }

            const auto& pj = cj.at("pins");
            const bool is_dip8_numbered =
                pj.is_object() && (pj.contains("1") || pj.contains("2") || pj.contains("3"));

            if (is_dip8_numbered) {
                auto read_dip_pin = [&](const char* num, NodeId& out_id) -> bool {
                    if (!pj.contains(num)) return false;
                    std::string ns;
                    if (!extract_node_string(pj.at(num), ns)) return false;
                    std::string ierr;
                    out_id = intern_node(out_netlist, ns, ierr);
                    return ierr.empty();
                };

                const std::string low_m = to_lower_ascii(comp.opamp.model);
                const bool is_single_741_308 = (low_m == "lm741" || low_m == "lm308");
                if (comp.opamp.is_lm386) {
                    // LM386 DIP-8: Pin 2 = IN-, Pin 3 = IN+, Pin 5 = VOUT, Pin 1 & 8 = Gain Set
                    NodeId p2 = kGroundNodeId, p3 = kGroundNodeId, p5 = kGroundNodeId;
                    if (!read_dip_pin("2", p2) || !read_dip_pin("3", p3) || !read_dip_pin("5", p5)) {
                        out_error = "LM386 '" + comp_id + "' DIP-8 requires pins '2', '3', and '5'.";
                        return false;
                    }
                    comp.pins.push_back({"in_pos", p3});
                    comp.pins.push_back({"in_neg", p2});
                    comp.pins.push_back({"out", p5});
                    NodeId p1 = kGroundNodeId, p8 = kGroundNodeId;
                    if (!explicit_gain && read_dip_pin("1", p1) && read_dip_pin("8", p8) &&
                        p1 != kGroundNodeId && p1 == p8) {
                        comp.opamp.open_loop_gain = 200.0;
                    }
                    NodeId p4 = kGroundNodeId, p6 = kGroundNodeId;
                    if (read_dip_pin("6", p6)) comp.pins.push_back({"vcc", p6});
                    if (read_dip_pin("4", p4)) comp.pins.push_back({"vee", p4});
                } else if (is_single_741_308) {
                    // LM741 / LM308 DIP-8: Pin 2 = IN-, Pin 3 = IN+, Pin 6 = OUT
                    NodeId p2 = kGroundNodeId, p3 = kGroundNodeId, p6 = kGroundNodeId;
                    if (!read_dip_pin("2", p2) || !read_dip_pin("3", p3) || !read_dip_pin("6", p6)) {
                        out_error = comp.opamp.model + " '" + comp_id + "' DIP-8 requires pins '2', '3', and '6'.";
                        return false;
                    }
                    comp.pins.push_back({"in_pos", p3});
                    comp.pins.push_back({"in_neg", p2});
                    comp.pins.push_back({"out", p6});
                    NodeId p4 = kGroundNodeId, p7 = kGroundNodeId;
                    if (read_dip_pin("7", p7)) comp.pins.push_back({"vcc", p7});
                    if (read_dip_pin("4", p4)) comp.pins.push_back({"vee", p4});
                } else {
                    // Dual Op-Amp DIP-8 (TL072 / JRC4558 / NE5532):
                    //   Channel A: Pin 3 (IN+), Pin 2 (IN-), Pin 1 (OUT)
                    //   Channel B: Pin 5 (IN+), Pin 6 (IN-), Pin 7 (OUT)
                    comp.opamp.is_dual_dip8 = true;
                    NodeId p1 = kGroundNodeId, p2 = kGroundNodeId, p3 = kGroundNodeId;
                    if (read_dip_pin("3", p3) && read_dip_pin("2", p2) && read_dip_pin("1", p1)) {
                        comp.pins.push_back({"in_pos_a", p3});
                        comp.pins.push_back({"in_neg_a", p2});
                        comp.pins.push_back({"out_a", p1});
                    }
                    NodeId p5 = kGroundNodeId, p6 = kGroundNodeId, p7 = kGroundNodeId;
                    if (read_dip_pin("5", p5) && read_dip_pin("6", p6) && read_dip_pin("7", p7)) {
                        comp.pins.push_back({"in_pos_b", p5});
                        comp.pins.push_back({"in_neg_b", p6});
                        comp.pins.push_back({"out_b", p7});
                    }
                    if (comp.pins.empty()) {
                        out_error = "Dual DIP-8 '" + comp_id + "' requires pins 1/2/3 or 5/6/7.";
                        return false;
                    }
                    NodeId p4 = kGroundNodeId, p8 = kGroundNodeId;
                    if (read_dip_pin("8", p8)) comp.pins.push_back({"vcc", p8});
                    if (read_dip_pin("4", p4)) comp.pins.push_back({"vee", p4});
                }
            } else {
                if (!parse_pin_list(
                        pj,
                        {"in_pos", "in_neg", "out"},
                        {"vcc", "vee"},
                        out_netlist,
                        comp.pins,
                        pin_err)) {
                    out_error = "OpAmp '" + comp_id + "': " + pin_err;
                    return false;
                }
            }
            break;
        }
        case ComponentType::Bjt: {
            std::string model = "2N3904";
            if (cj.contains("model") && cj.at("model").is_string()) {
                model = trim_ascii(cj.at("model").get<std::string>());
            }
            comp.bjt = default_bjt_params(model, cj.at("type").get<std::string>());
            if (cj.contains("polarity") && cj.at("polarity").is_string()) {
                const std::string pol = to_lower_ascii(trim_ascii(cj.at("polarity").get<std::string>()));
                if (pol == "pnp") {
                    comp.bjt.polarity = BjtPolarity::Pnp;
                } else if (pol == "npn") {
                    comp.bjt.polarity = BjtPolarity::Npn;
                } else {
                    out_error = "BJT '" + comp_id + "' has invalid polarity '" + pol + "'.";
                    return false;
                }
            }
            if (cj.contains("beta")) {
                double b = 0.0;
                if (!parse_json_value_number(cj.at("beta"), b) || b <= 1.0) {
                    out_error = "BJT '" + comp_id + "' requires beta > 1.";
                    return false;
                }
                comp.bjt.beta_f = b;
            }
            if (cj.contains("is")) {
                double is_val = 0.0;
                if (!parse_json_value_number(cj.at("is"), is_val) || is_val <= 0.0) {
                    out_error = "BJT '" + comp_id + "' requires positive 'is'.";
                    return false;
                }
                comp.bjt.saturation_current = is_val;
            }
            if (!parse_pin_list(cj.at("pins"), {"c", "b", "e"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "BJT '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        case ComponentType::Jfet: {
            std::string model = "J201";
            if (cj.contains("model") && cj.at("model").is_string()) {
                model = trim_ascii(cj.at("model").get<std::string>());
            }
            comp.jfet = default_jfet_params(model);
            if (cj.contains("vp")) {
                double vp = 0.0;
                if (!parse_json_value_number(cj.at("vp"), vp) || vp >= 0.0) {
                    out_error = "JFET '" + comp_id + "' requires negative pinch-off voltage 'vp'.";
                    return false;
                }
                comp.jfet.pinch_off_voltage = vp;
            }
            if (cj.contains("idss")) {
                double idss = 0.0;
                if (!parse_json_value_number(cj.at("idss"), idss) || idss <= 0.0) {
                    out_error = "JFET '" + comp_id + "' requires positive 'idss'.";
                    return false;
                }
                comp.jfet.idss = idss;
            }
            if (!parse_pin_list(cj.at("pins"), {"d", "g", "s"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "JFET '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        case ComponentType::Triode: {
            std::string model = "12AX7";
            if (cj.contains("model") && cj.at("model").is_string()) {
                model = trim_ascii(cj.at("model").get<std::string>());
            }
            comp.triode = default_triode_params(model);
            if (!parse_pin_list(cj.at("pins"), {"p", "g", "k"}, {}, out_netlist, comp.pins, pin_err)) {
                out_error = "Triode '" + comp_id + "': " + pin_err;
                return false;
            }
            break;
        }
        }

        const std::size_t comp_index = out_netlist.components.size();
        for (const auto& pin : comp.pins) {
            out_netlist.nodes[pin.node].connections.push_back(NodeConnection{
                .component_index = comp_index,
                .pin_name = pin.pin_name,
            });
        }
        out_netlist.components.push_back(std::move(comp));
    }

    // Verify that input_node, output_node, and ground actually participate in the graph.
    if (out_netlist.nodes[kGroundNodeId].connections.empty()) {
        out_error = "Circuit has no connection to ground node ('0').";
        return false;
    }
    if (out_netlist.nodes[out_netlist.input_node].connections.empty()) {
        out_error = "Circuit 'input_node' is not connected to any component.";
        return false;
    }
    if (out_netlist.nodes[out_netlist.output_node].connections.empty()) {
        out_error = "Circuit 'output_node' is not connected to any component.";
        return false;
    }

    return true;
    } catch (const std::exception& ex) {
        out_netlist = CircuitNetlist{};
        out_error = std::string("Invalid netlist JSON: ") + ex.what();
        return false;
    }
}

bool parse_netlist_file(
    const std::filesystem::path& file_path,
    CircuitNetlist& out_netlist,
    std::string& out_error) {
    out_netlist = CircuitNetlist{};
    out_error.clear();

    std::ifstream ifs(file_path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        out_error = "Could not open netlist file: " + file_path.string();
        return false;
    }

    std::ostringstream ss;
    ss << ifs.rdbuf();
    return parse_netlist_json(ss.str(), out_netlist, out_error);
}

} // namespace tonegrid::dsp::spice
