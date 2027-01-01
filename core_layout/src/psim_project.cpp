#include "tonegrid/layout/psim_project.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <unordered_map>

#include "json.hpp"

namespace tonegrid::layout {

namespace {

std::string trim_copy(std::string_view s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])) != 0) ++b;
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])) != 0) --e;
    return std::string(s.substr(b, e - b));
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

double multiplier_for_prefix(char prefix) noexcept {
    switch (prefix) {
    case 'p': case 'P': return 1.0e-12;
    case 'n': case 'N': return 1.0e-9;
    case 'u': case 'U': return 1.0e-6;
    case 'm': return 1.0e-3;
    case 'r': case 'R': return 1.0;
    case 'k': case 'K': return 1.0e3;
    case 'M': return 1.0e6;
    case 'g': case 'G': return 1.0e9;
    default: return 0.0;
    }
}

std::string format_compact_number(double v) {
    char buf[32];
    if (std::fabs(v - std::round(v)) < 1.0e-3) {
        std::snprintf(buf, sizeof(buf), "%.0f", std::round(v));
    } else if (std::fabs(v * 10.0 - std::round(v * 10.0)) < 1.0e-2) {
        std::snprintf(buf, sizeof(buf), "%.1f", v);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", v);
    }
    return std::string(buf);
}

std::string canonical_component_type(std::string_view raw) {
    const std::string low = to_lower_ascii(trim_copy(raw));
    if (low == "r" || low == "resistor") return "R";
    if (low == "c" || low == "capacitor" || low == "cap") return "C";
    if (low == "pot" || low == "potentiometer" || low == "vr") return "Pot";
    if (low == "d" || low == "diode" || low == "led") return "Diode";
    if (low == "opamp" || low == "op_amp" || low == "op-amp") return "OpAmp";
    if (low == "ic" || low == "chip") return "OpAmp";
    if (low == "bjt" || low == "npn" || low == "pnp" || low == "transistor") return "BJT";
    if (low == "jfet" || low == "fet") return "JFET";
    if (low == "triode" || low == "tube" || low == "valve") return "Triode";
    return std::string(raw);
}

// Removes UTF-8 "Ω" (0xCE 0xA9), "µ" (0xC2 0xB5 -> 'u'), "Ohm", "F" trailing units before parsing.
std::string sanitize_engineering_string(std::string_view text) {
    std::string s = trim_copy(text);
    // Replace UTF-8 micro sign U+00B5 (\xC2\xB5) and Greek mu U+03BC (\xCE\xBC) with 'u'
    for (const std::string_view mu : {"\xC2\xB5", "\xCE\xBC"}) {
        std::size_t pos = 0;
        while ((pos = s.find(mu, pos)) != std::string::npos) {
            s.replace(pos, mu.size(), "u");
            pos += 1;
        }
    }
    // Strip UTF-8 Ohm sign U+03A9 (\xCE\xA9) and U+2126 (\xE2\x84\xA6)
    for (const std::string_view ohm : {"\xCE\xA9", "\xE2\x84\xA6"}) {
        std::size_t pos = 0;
        while ((pos = s.find(ohm, pos)) != std::string::npos) {
            s.erase(pos, ohm.size());
        }
    }
    // Remove inner whitespace
    s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) { return std::isspace(c) != 0; }), s.end());
    // Strip trailing "ohm"/"ohms" (case-insensitive)
    const std::string low = to_lower_ascii(s);
    if (low.size() >= 4 && low.ends_with("ohms")) {
        s.resize(s.size() - 4);
    } else if (low.size() >= 3 && low.ends_with("ohm")) {
        s.resize(s.size() - 3);
    }
    // Strip trailing 'F'/'f' when preceded by a digit or SI prefix
    if (s.size() >= 2 && (s.back() == 'F' || s.back() == 'f')) {
        s.pop_back();
    }
    return s;
}

} // namespace

bool parse_engineering_value(std::string_view text, double& out_value) noexcept {
    const std::string s = sanitize_engineering_string(text);
    if (s.empty()) {
        return false;
    }

    // Handle "Meg" / "meg" suffix (e.g. "1Meg", "2.2Meg")
    const std::string low = to_lower_ascii(s);
    if (low.size() > 3 && low.ends_with("meg")) {
        const std::string num_str = s.substr(0, s.size() - 3);
        char* end = nullptr;
        const double base = std::strtod(num_str.c_str(), &end);
        if (end != num_str.c_str() && *end == '\0' && std::isfinite(base)) {
            out_value = base * 1.0e6;
            return true;
        }
    }

    // Handle European / RKM notation like "4k7", "2M2", "47R5", "4n7"
    for (std::size_t i = 1; i + 1 < s.size(); ++i) {
        const char ch = s[i];
        const double mult = multiplier_for_prefix(ch);
        if (mult > 0.0 && std::isdigit(static_cast<unsigned char>(s[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            std::string combined = s.substr(0, i) + "." + s.substr(i + 1);
            char* end = nullptr;
            const double base = std::strtod(combined.c_str(), &end);
            if (end != combined.c_str() && *end == '\0' && std::isfinite(base)) {
                out_value = base * mult;
                return true;
            }
        }
    }

    // Standard numeric + optional single-letter SI prefix ("4.7k", "47n", "100u", "1M", "470R")
    char* end = nullptr;
    const double base = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(base)) {
        return false;
    }
    if (*end == '\0') {
        out_value = base;
        return true;
    }
    if (end[1] == '\0') {
        const double mult = multiplier_for_prefix(*end);
        if (mult > 0.0) {
            out_value = base * mult;
            return true;
        }
    }
    return false;
}

std::string format_engineering_pretty(std::string_view type, double val) {
    if (!(val > 0.0) || !std::isfinite(val)) {
        return "0";
    }
    if (type == "R" || type == "Pot") {
        if (val >= 1.0e6) return format_compact_number(val / 1.0e6) + " M\xCE\xA9";
        if (val >= 1.0e3) return format_compact_number(val / 1.0e3) + " k\xCE\xA9";
        return format_compact_number(val) + " \xCE\xA9";
    }
    if (type == "C") {
        if (val >= 1.0e-6) return format_compact_number(val * 1.0e6) + " \xC2\xB5""F";
        if (val >= 1.0e-9) return format_compact_number(val * 1.0e9) + " nF";
        return format_compact_number(val * 1.0e12) + " pF";
    }
    return format_compact_number(val);
}

std::string format_value_pretty(std::string_view type, std::string_view raw_value) {
    if (type == "R" || type == "C" || type == "Pot") {
        double parsed = 0.0;
        if (parse_engineering_value(raw_value, parsed) && parsed > 0.0) {
            return format_engineering_pretty(type, parsed);
        }
    }
    return std::string(raw_value);
}

std::string infer_default_footprint(std::string_view type, std::string_view raw_value) {
    if (type == "R") return "AXIAL";
    if (type == "C") {
        double farads = 0.0;
        if (parse_engineering_value(raw_value, farads)) {
            if (farads >= 1.0e-6) return "ELECTROLYTIC";
            if (farads <= 1.5e-9) return "CERAMIC";
        }
        return "FILM";
    }
    if (type == "Diode") {
        const std::string low = to_lower_ascii(raw_value);
        if (low.find("led") != std::string::npos) return "LED-5MM";
        if (low == "1n34a" || low == "germanium") return "DO-7";
        return "DO-35";
    }
    if (type == "OpAmp" || type == "IC") return "DIP-8";
    if (type == "BJT" || type == "JFET") return "TO-92";
    if (type == "Triode") return "NOVAL-9";
    if (type == "Pot") return "POT-3";
    return "STD";
}

void rebuild_psim_nets(PsimProject& project) {
    std::map<std::string, std::vector<std::string>> net_map;
    for (const auto& c : project.components) {
        for (const auto& p : c.pins) {
            if (p.net_name.empty()) continue;
            net_map[p.net_name].push_back(c.id + "." + p.pin_name);
        }
    }
    project.nets.clear();
    project.nets.reserve(net_map.size());
    for (auto& [net_name, refs] : net_map) {
        project.nets.push_back(PsimNet{.name = net_name, .pin_refs = std::move(refs)});
    }
}

std::string serialize_psim_json(const PsimProject& project) {
    using nlohmann::json;

    PsimProject copy = project;
    rebuild_psim_nets(copy);

    json root;
    root["format_version"] = 2;

    // 1. meta
    root["meta"] = {
        {"name", copy.meta.name},
        {"author", copy.meta.author},
        {"date", copy.meta.date},
        {"supply_voltage", copy.meta.supply_voltage},
        {"input_net", copy.meta.input_net},
        {"output_net", copy.meta.output_net},
    };

    // 2. components
    json comps_arr = json::array();
    for (const auto& c : copy.components) {
        json cj;
        cj["id"] = c.id;
        cj["type"] = c.type;
        cj["label"] = c.label.empty() ? c.id : c.label;
        cj["value"] = c.value;
        cj["footprint"] = c.footprint.empty() ? infer_default_footprint(c.type, c.value) : c.footprint;
        if (!c.model.empty()) {
            cj["model"] = c.model;
        }
        if (c.type == "Pot") {
            cj["taper"] = c.pot_taper;
            cj["position"] = c.pot_position;
        }
        if (c.type == "BJT") {
            cj["polarity"] = c.bjt_polarity;
        }

        json pins_obj = json::object();
        for (const auto& p : c.pins) {
            pins_obj[p.pin_name] = p.net_name;
        }
        cj["pins"] = std::move(pins_obj);
        comps_arr.push_back(std::move(cj));
    }
    root["components"] = std::move(comps_arr);

    // 3. nets
    json nets_arr = json::array();
    for (const auto& n : copy.nets) {
        nets_arr.push_back({
            {"name", n.name},
            {"pins", n.pin_refs},
        });
    }
    root["nets"] = std::move(nets_arr);

    // 4. layout
    json lay;
    lay["has_layout"] = copy.layout.has_layout;
    lay["board_type"] = (copy.layout.board_type == BoardType::Breadboard) ? "breadboard" : "stripboard";
    lay["columns"] = copy.layout.columns;
    lay["rows"] = copy.layout.rows;

    json placements = json::array();
    for (const auto& c : copy.components) {
        json pj;
        pj["id"] = c.id;
        pj["x"] = c.x;
        pj["y"] = c.y;
        pj["rotation"] = c.rotation;
        json pp_arr = json::array();
        for (const auto& pp : c.placed_pins) {
            pp_arr.push_back({
                {"pin", pp.pin_name},
                {"net", pp.net_name},
                {"col", pp.pos.col},
                {"row", pp.pos.row},
            });
        }
        pj["pins"] = std::move(pp_arr);
        placements.push_back(std::move(pj));
    }
    lay["placements"] = std::move(placements);

    json cuts = json::array();
    for (const auto& cut : copy.layout.track_cuts) {
        cuts.push_back({{"col", cut.col}, {"row", cut.row}});
    }
    lay["track_cuts"] = std::move(cuts);

    json jmps = json::array();
    for (const auto& j : copy.layout.jumpers) {
        jmps.push_back({
            {"a", {{"col", j.a.col}, {"row", j.a.row}}},
            {"b", {{"col", j.b.col}, {"row", j.b.row}}},
        });
    }
    lay["jumpers"] = std::move(jmps);

    json terms = json::array();
    for (const auto& t : copy.layout.terminals) {
        terms.push_back({{"net", t.net_name}, {"col", t.pos.col}, {"row", t.pos.row}});
    }
    lay["terminals"] = std::move(terms);

    root["layout"] = std::move(lay);

    return root.dump(2, ' ', false, json::error_handler_t::replace);
}

namespace {

std::string safe_json_str(const nlohmann::json& obj, const char* key, std::string_view fallback) {
    if (!obj.is_object() || !obj.contains(key)) return std::string(fallback);
    const auto& v = obj[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number_integer()) return std::to_string(v.get<long long>());
    if (v.is_number()) return format_compact_number(v.get<double>());
    return std::string(fallback);
}

double safe_json_double(const nlohmann::json& obj, const char* key, double fallback) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number()) {
        const double d = v.get<double>();
        return std::isfinite(d) ? d : fallback;
    }
    if (v.is_string()) {
        double parsed = 0.0;
        if (parse_engineering_value(v.get<std::string>(), parsed) && std::isfinite(parsed)) {
            return parsed;
        }
    }
    return fallback;
}

int safe_json_int(const nlohmann::json& obj, const char* key, int fallback) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number_integer()) return static_cast<int>(std::clamp<long long>(v.get<long long>(), -10000, 10000));
    if (v.is_number()) {
        const double d = v.get<double>();
        return std::isfinite(d) ? static_cast<int>(std::clamp(d, -10000.0, 10000.0)) : fallback;
    }
    return fallback;
}

bool safe_json_bool(const nlohmann::json& obj, const char* key, bool fallback) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number_integer()) return v.get<long long>() != 0;
    return fallback;
}

} // namespace

bool deserialize_psim_json(
    std::string_view json_text,
    PsimProject& out_project,
    std::string& out_error,
    std::vector<std::string>* out_warnings) {
    using nlohmann::json;

    out_error.clear();
    if (out_warnings != nullptr) {
        out_warnings->clear();
    }

    try {
        const json root = json::parse(json_text.begin(), json_text.end());
        if (!root.is_object()) {
            out_error = "Root JSON element must be an object.";
            return false;
        }

        PsimProject proj;
        proj.format_version = safe_json_int(root, "format_version", 2);

        // Parse meta (supports both .psim v2 `meta` object and legacy v1 top-level fields)
        if (root.contains("meta") && root["meta"].is_object()) {
            const auto& m = root["meta"];
            proj.meta.name = safe_json_str(m, "name", "Untitled Pedal");
            proj.meta.author = safe_json_str(m, "author", "ToneGrid User");
            proj.meta.date = safe_json_str(m, "date", "2026-01-01");
            proj.meta.supply_voltage = safe_json_double(m, "supply_voltage", 9.0);
            proj.meta.input_net = safe_json_str(m, "input_net", "in");
            proj.meta.output_net = safe_json_str(m, "output_net", "out");
        } else {
            proj.meta.name = safe_json_str(root, "name", "Imported Circuit");
            proj.meta.author = "ToneGrid";
            proj.meta.supply_voltage = safe_json_double(root, "supply_voltage", 9.0);
            proj.meta.input_net = safe_json_str(root, "input_node", safe_json_str(root, "input", "in"));
            proj.meta.output_net = safe_json_str(root, "output_node", safe_json_str(root, "output", "out"));
        }

        if (!root.contains("components") || !root["components"].is_array()) {
            out_error = "Project JSON is missing 'components' array.";
            return false;
        }

        std::unordered_map<std::string, std::size_t> id_to_idx;
        for (const auto& cj : root["components"]) {
            if (!cj.is_object()) continue;

            PsimComponent c;
            c.id = safe_json_str(cj, "id", "");
            if (c.id.empty()) {
                c.id = "X" + std::to_string(proj.components.size() + 1);
                if (out_warnings != nullptr) {
                    out_warnings->push_back("Component missing 'id'; assigned " + c.id);
                }
            }
            c.type = canonical_component_type(safe_json_str(cj, "type", "R"));
            c.label = safe_json_str(cj, "label", c.id);

            // Value may be string ("4.7k") or number (4700)
            if (cj.contains("value")) {
                if (cj["value"].is_string()) {
                    c.value = cj["value"].get<std::string>();
                } else if (cj["value"].is_number()) {
                    const double num_v = cj["value"].get<double>();
                    if (std::isfinite(num_v)) {
                        c.value = format_compact_number(num_v);
                    }
                }
            }
            if (cj.contains("model") && cj["model"].is_string()) {
                c.model = cj["model"].get<std::string>();
                if (c.value.empty()) {
                    c.value = c.model;
                }
            } else if (c.type == "Diode" || c.type == "OpAmp" || c.type == "BJT" ||
                       c.type == "JFET" || c.type == "Triode") {
                c.model = c.value;
            }

            if (c.type == "Pot") {
                c.pot_taper = safe_json_str(cj, "taper", "linear");
                c.pot_position = std::clamp(safe_json_double(cj, "position", 0.5), 0.0, 1.0);
            }
            if (c.type == "BJT") {
                c.bjt_polarity = safe_json_str(cj, "polarity", "NPN");
            }

            // Validate engineering value for passives
            if (c.type == "R" || c.type == "C" || c.type == "Pot") {
                double parsed = 0.0;
                if (!parse_engineering_value(c.value, parsed) || !(parsed > 0.0)) {
                    if (out_warnings != nullptr) {
                        out_warnings->push_back("Unrecognized value '" + c.value + "' on " + c.id + " (" + c.type + ")");
                    }
                }
            }

            c.footprint = safe_json_str(cj, "footprint", "");
            if (c.footprint.empty()) {
                c.footprint = infer_default_footprint(c.type, c.value.empty() ? c.model : c.value);
            }

            // Pins can be an object {"1":"in","2":"out"} or array [{"pin":"1","net":"in"}]
            if (cj.contains("pins")) {
                if (cj["pins"].is_object()) {
                    for (auto it = cj["pins"].begin(); it != cj["pins"].end(); ++it) {
                        if (it.value().is_string()) {
                            c.pins.push_back(LayoutPinSpec{it.key(), it.value().get<std::string>()});
                        }
                    }
                } else if (cj["pins"].is_array()) {
                    for (const auto& pj : cj["pins"]) {
                        if (pj.is_object()) {
                            c.pins.push_back(LayoutPinSpec{
                                safe_json_str(pj, "pin", safe_json_str(pj, "name", "")),
                                safe_json_str(pj, "net", ""),
                            });
                        }
                    }
                }
            }

            id_to_idx[c.id] = proj.components.size();
            proj.components.push_back(std::move(c));
        }

        // Apply `nets` section if present (merges any net assignments not already in components[].pins)
        if (root.contains("nets") && root["nets"].is_array()) {
            for (const auto& nj : root["nets"]) {
                if (!nj.is_object()) continue;
                const std::string net_name = safe_json_str(nj, "name", "");
                if (net_name.empty()) continue;
                if (nj.contains("pins") && nj["pins"].is_array()) {
                    for (const auto& ref_val : nj["pins"]) {
                        if (!ref_val.is_string()) continue;
                        const std::string ref = ref_val.get<std::string>();
                        const std::size_t dot = ref.find('.');
                        if (dot == std::string::npos) continue;
                        const std::string cid = ref.substr(0, dot);
                        const std::string pname = ref.substr(dot + 1);
                        auto it = id_to_idx.find(cid);
                        if (it == id_to_idx.end()) continue;
                        auto& comp = proj.components[it->second];
                        bool found_pin = false;
                        for (auto& existing : comp.pins) {
                            if (existing.pin_name == pname) {
                                if (existing.net_name.empty()) existing.net_name = net_name;
                                found_pin = true;
                                break;
                            }
                        }
                        if (!found_pin) {
                            comp.pins.push_back(LayoutPinSpec{pname, net_name});
                        }
                    }
                }
            }
        }

        // Check for floating pins / nets warnings
        if (out_warnings != nullptr) {
            std::map<std::string, int> net_degree;
            for (const auto& c : proj.components) {
                for (const auto& p : c.pins) {
                    if (!p.net_name.empty()) {
                        ++net_degree[p.net_name];
                    } else {
                        out_warnings->push_back("Unconnected pin " + c.id + "." + p.pin_name);
                    }
                }
            }
            for (const auto& [net_name, deg] : net_degree) {
                if (deg == 1 && net_name != proj.meta.input_net &&
                    net_name != proj.meta.output_net && net_name != "0" &&
                    net_name != "GND" && net_name != "vcc") {
                    out_warnings->push_back("Net '" + net_name + "' has only 1 connected pin (possible open circuit).");
                }
            }
        }

        rebuild_psim_nets(proj);

        // Parse layout section if present
        if (root.contains("layout") && root["layout"].is_object()) {
            const auto& lay = root["layout"];
            proj.layout.has_layout = safe_json_bool(lay, "has_layout", false);
            const std::string btype = to_lower_ascii(safe_json_str(lay, "board_type", "breadboard"));
            proj.layout.board_type = (btype == "stripboard") ? BoardType::Stripboard : BoardType::Breadboard;
            proj.layout.columns = std::clamp(
                safe_json_int(lay, "columns", proj.layout.board_type == BoardType::Breadboard ? 30 : 20), 4, 256);
            proj.layout.rows = std::clamp(
                safe_json_int(lay, "rows", proj.layout.board_type == BoardType::Breadboard ? Board::kBreadboardRows : 10), 4, 128);

            if (lay.contains("placements") && lay["placements"].is_array()) {
                for (const auto& pj : lay["placements"]) {
                    if (!pj.is_object()) continue;
                    const std::string cid = safe_json_str(pj, "id", "");
                    auto it = id_to_idx.find(cid);
                    if (it == id_to_idx.end()) continue;
                    auto& c = proj.components[it->second];
                    c.x = safe_json_int(pj, "x", 0);
                    c.y = safe_json_int(pj, "y", 0);
                    c.rotation = safe_json_int(pj, "rotation", 0);
                    c.placed_pins.clear();
                    if (pj.contains("pins") && pj["pins"].is_array()) {
                        for (const auto& pp : pj["pins"]) {
                            if (!pp.is_object()) continue;
                            c.placed_pins.push_back(PlacedPin{
                                .pin_name = safe_json_str(pp, "pin", ""),
                                .net_name = safe_json_str(pp, "net", ""),
                                .pos = GridPos{.col = safe_json_int(pp, "col", 0), .row = safe_json_int(pp, "row", 0)},
                            });
                        }
                    }
                }
            }

            if (lay.contains("track_cuts") && lay["track_cuts"].is_array()) {
                for (const auto& cj : lay["track_cuts"]) {
                    if (cj.is_object()) {
                        proj.layout.track_cuts.push_back(GridPos{safe_json_int(cj, "col", 0), safe_json_int(cj, "row", 0)});
                    }
                }
            }

            if (lay.contains("jumpers") && lay["jumpers"].is_array()) {
                for (const auto& jj : lay["jumpers"]) {
                    if (jj.is_object() && jj.contains("a") && jj["a"].is_object() &&
                        jj.contains("b") && jj["b"].is_object()) {
                        proj.layout.jumpers.push_back(Jumper{
                            .a = GridPos{safe_json_int(jj["a"], "col", 0), safe_json_int(jj["a"], "row", 0)},
                            .b = GridPos{safe_json_int(jj["b"], "col", 0), safe_json_int(jj["b"], "row", 0)},
                        });
                    }
                }
            }

            if (lay.contains("terminals") && lay["terminals"].is_array()) {
                for (const auto& tj : lay["terminals"]) {
                    if (tj.is_object()) {
                        proj.layout.terminals.push_back(ExternalTerminal{
                            .net_name = safe_json_str(tj, "net", ""),
                            .pos = GridPos{safe_json_int(tj, "col", 0), safe_json_int(tj, "row", 0)},
                        });
                    }
                }
            }
        }

        out_project = std::move(proj);
        return true;
    } catch (const std::exception& e) {
        out_error = std::string("Invalid .psim JSON: ") + e.what();
        return false;
    }
}

std::string psim_to_spice_json(const PsimProject& project) {
    using nlohmann::json;

    json root;
    root["format_version"] = 1;
    root["name"] = project.meta.name;
    root["supply_voltage"] = project.meta.supply_voltage;
    root["input_node"] = project.meta.input_net.empty() ? "in" : project.meta.input_net;
    root["output_node"] = project.meta.output_net.empty() ? "out" : project.meta.output_net;

    json comps = json::array();
    for (const auto& c : project.components) {
        if (c.type == "Terminal") continue;
        json cj;
        cj["id"] = c.id;
        cj["type"] = c.type;

        if (c.type == "R" || c.type == "C" || c.type == "Pot") {
            double parsed = 0.0;
            if (parse_engineering_value(c.value, parsed) && parsed > 0.0) {
                cj["value"] = parsed;
            } else {
                cj["value"] = c.value;
            }
            if (c.type == "Pot") {
                cj["label"] = c.label.empty() ? c.id : c.label;
                cj["taper"] = c.pot_taper;
                cj["position"] = c.pot_position;
            }
        } else {
            cj["model"] = c.model.empty() ? c.value : c.model;
            if (c.type == "BJT") {
                cj["polarity"] = c.bjt_polarity;
            }
        }

        json pins_obj = json::object();
        for (const auto& p : c.pins) {
            pins_obj[p.pin_name] = p.net_name;
        }
        cj["pins"] = std::move(pins_obj);
        comps.push_back(std::move(cj));
    }
    root["components"] = std::move(comps);
    return root.dump(2, ' ', false, json::error_handler_t::replace);
}

LayoutNetlist psim_to_layout_netlist(const PsimProject& project) {
    LayoutNetlist out;
    out.name = project.meta.name;

    std::set<std::string> ext;
    ext.insert(project.meta.input_net.empty() ? "in" : project.meta.input_net);
    ext.insert(project.meta.output_net.empty() ? "out" : project.meta.output_net);
    ext.insert("0");
    for (const auto& c : project.components) {
        for (const auto& p : c.pins) {
            if (p.net_name == "vcc" || p.net_name == "VCC") {
                ext.insert(p.net_name);
            }
        }
    }
    out.external_nets.assign(ext.begin(), ext.end());

    for (const auto& c : project.components) {
        if (c.type == "Terminal") continue;
        LayoutComponentSpec spec;
        spec.id = c.id;
        spec.type = c.type;
        spec.value_label = !c.value.empty() ? format_value_pretty(c.type, c.value) : c.model;
        spec.pins = c.pins;
        out.components.push_back(std::move(spec));
    }
    return out;
}

std::optional<Board> psim_to_board(const PsimProject& project) {
    if (!project.layout.has_layout) {
        return std::nullopt;
    }

    Board board = (project.layout.board_type == BoardType::Breadboard)
                      ? Board::create_breadboard(std::max(10, project.layout.columns))
                      : Board::create_stripboard(std::max(10, project.layout.columns), std::max(6, project.layout.rows));

    for (const auto& cut : project.layout.track_cuts) {
        board.add_track_cut(cut);
    }
    for (const auto& j : project.layout.jumpers) {
        board.add_jumper(j.a, j.b);
    }
    for (const auto& t : project.layout.terminals) {
        board.add_terminal(t);
    }
    for (const auto& c : project.components) {
        if (c.placed_pins.empty()) continue;
        PlacedComponent pc;
        pc.id = c.id;
        pc.type = c.type;
        pc.value_label = !c.value.empty() ? format_value_pretty(c.type, c.value) : c.model;
        pc.rotation = c.rotation;
        pc.pins = c.placed_pins;
        board.add_component(std::move(pc));
    }

    if (board.components().empty() && !project.components.empty()) {
        return std::nullopt;
    }
    return board;
}

void sync_board_into_psim(PsimProject& project, const Board& board, bool sync_electrical_nets) {
    project.layout.has_layout = true;
    project.layout.board_type = board.type();
    project.layout.columns = board.dimensions().columns;
    project.layout.rows = board.dimensions().rows;
    project.layout.track_cuts = board.track_cuts();
    project.layout.jumpers = board.jumpers();
    project.layout.terminals = board.terminals();

    std::unordered_map<std::string, const PlacedComponent*> placed_map;
    for (const auto& pc : board.components()) {
        placed_map[pc.id] = &pc;
    }

    for (auto& c : project.components) {
        auto it = placed_map.find(c.id);
        if (it == placed_map.end()) continue;
        const PlacedComponent& pc = *(it->second);
        c.rotation = pc.rotation;
        c.placed_pins = pc.pins;
        if (!pc.pins.empty()) {
            c.x = pc.pins.front().pos.col;
            c.y = pc.pins.front().pos.row;
        }
        if (sync_electrical_nets && !pc.pins.empty()) {
            c.pins.clear();
            c.pins.reserve(pc.pins.size());
            for (const auto& pp : pc.pins) {
                c.pins.push_back(LayoutPinSpec{pp.pin_name, pp.net_name});
            }
        }
    }
    rebuild_psim_nets(project);
}

} // namespace tonegrid::layout
