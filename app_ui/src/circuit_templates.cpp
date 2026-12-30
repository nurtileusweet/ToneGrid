#include "circuit_templates.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace tonegrid::ui {

namespace {

struct TplPart {
    const char* prefix;
    const char* type;
    const char* label;
    const char* value;
    const char* model;
    const char* pot_taper;
    double pot_pos;
    std::vector<std::pair<const char*, const char*>> pins; // pin_name -> local_net ("$IN", "$OUT", "0", "vcc", or "$n1")
    float dx;
    float dy;
    int rot;
};

std::string next_unique_id(const layout::PsimProject& project, const std::string& prefix) {
    std::unordered_set<std::string> used;
    for (const auto& c : project.components) used.insert(c.id);
    for (int i = 1; i < 10000; ++i) {
        std::string cand = prefix + std::to_string(i);
        if (!used.contains(cand)) return cand;
    }
    return prefix + "99";
}

std::string next_unique_namespace(const layout::PsimProject& project) {
    std::unordered_set<std::string> used_nets;
    for (const auto& c : project.components) {
        for (const auto& p : c.pins) used_nets.insert(p.net_name);
    }
    for (int k = 1; k < 10000; ++k) {
        std::string pfx = "b" + std::to_string(k) + "_";
        bool collision = false;
        for (const auto& n : used_nets) {
            if (n.starts_with(pfx)) {
                collision = true;
                break;
            }
        }
        if (!collision) return pfx;
    }
    return "blk_";
}

std::vector<TplPart> build_template_parts(int idx) {
    switch (idx) {
    case 0: // Input Buffer & Pull-Down (Anti-Pop)
        return {
            {"R", "R", "R_pd", "1M", "", "linear", 0.5, {{"a", "$IN"}, {"b", "0"}}, -3.0f, 3.0f, 90},
            {"C", "C", "C_in", "22nF", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$n1"}}, 0.0f, 0.0f, 0},
            {"R", "R", "R_in", "10k", "", "linear", 0.5, {{"a", "$n1"}, {"b", "$OUT"}}, 5.0f, 0.0f, 0},
            {"R", "R", "R_bias", "1M", "", "linear", 0.5, {{"a", "$OUT"}, {"b", "0"}}, 7.0f, 3.0f, 90},
        };
    case 1: // Low-Cut / Tight HPF (~160 Hz)
        return {
            {"C", "C", "C_hp", "10nF", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$OUT"}}, 0.0f, 0.0f, 0},
            {"R", "R", "R_hp", "100k", "", "linear", 0.5, {{"a", "$OUT"}, {"b", "0"}}, 3.0f, 3.5f, 90},
        };
    case 2: // High-Cut / Smooth LPF (~4.8 kHz)
        return {
            {"R", "R", "R_lp", "10k", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$OUT"}}, 0.0f, 0.0f, 0},
            {"C", "C", "C_lp", "3.3nF", "", "linear", 0.5, {{"a", "$OUT"}, {"b", "0"}}, 3.0f, 3.5f, 90},
        };
    case 3: // Marshall FMV 3-Band Tone Stack
        return {
            {"R", "R", "R_slp", "39k", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$slp"}}, 0.0f, 2.0f, 0},
            {"C", "C", "C_tr", "470pF", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$tr_cw"}}, 0.0f, -2.5f, 0},
            {"C", "C", "C_bs", "22nF", "", "linear", 0.5, {{"a", "$slp"}, {"b", "$bm"}}, 5.0f, 1.5f, 0},
            {"C", "C", "C_md", "22nF", "", "linear", 0.5, {{"a", "$slp"}, {"b", "$md_cw"}}, 5.0f, 5.0f, 0},
            {"VR", "Pot", "Bass", "100k", "", "log", 0.55, {{"cw", "$md_cw"}, {"wiper", "$md_cw"}, {"ccw", "$bm"}}, 10.0f, 2.0f, 0},
            {"VR", "Pot", "Middle", "25k", "", "linear", 0.60, {{"cw", "$md_cw"}, {"wiper", "$md_w"}, {"ccw", "0"}}, 10.0f, 6.0f, 0},
            {"VR", "Pot", "Treble", "100k", "", "linear", 0.60, {{"cw", "$tr_cw"}, {"wiper", "$OUT"}, {"ccw", "$md_w"}}, 10.0f, -2.5f, 0},
        };
    case 4: // Big Muff Passive Tilt Tone Stack
        return {
            {"R", "R", "R_lo", "39k", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$lo"}}, 0.0f, 2.5f, 0},
            {"C", "C", "C_lo", "10nF", "", "linear", 0.5, {{"a", "$lo"}, {"b", "0"}}, 2.5f, 6.0f, 90},
            {"C", "C", "C_hi", "3.9nF", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$hi"}}, 0.0f, -2.5f, 0},
            {"R", "R", "R_hi", "22k", "", "linear", 0.5, {{"a", "$hi"}, {"b", "0"}}, 2.5f, -6.0f, 270},
            {"VR", "Pot", "Tone", "100k", "", "linear", 0.55, {{"cw", "$hi"}, {"wiper", "$OUT"}, {"ccw", "$lo"}}, 7.0f, 0.0f, 0},
        };
    case 5: // Op-Amp Soft Clipper (Tube Screamer Style)
        return {
            {"U", "OpAmp", "U_drv", "TL072", "TL072", "linear", 0.5, {{"in_pos", "$IN"}, {"in_neg", "$fb"}, {"out", "$OUT"}}, 2.0f, 0.0f, 0},
            {"R", "R", "R_fb", "4.7k", "", "linear", 0.5, {{"a", "$fb"}, {"b", "$fc"}}, -3.0f, 3.0f, 0},
            {"C", "C", "C_fb", "47nF", "", "linear", 0.5, {{"a", "$fc"}, {"b", "0"}}, -5.5f, 6.0f, 90},
            {"VR", "Pot", "Drive", "500k", "", "log", 0.60, {{"cw", "$OUT"}, {"wiper", "$fb"}, {"ccw", "$fb"}}, 2.0f, -4.0f, 0},
            {"D", "Diode", "D_s1", "1N4148", "1N4148", "linear", 0.5, {{"anode", "$fb"}, {"cathode", "$OUT"}}, 2.0f, -7.5f, 0},
            {"D", "Diode", "D_s2", "1N4148", "1N4148", "linear", 0.5, {{"anode", "$OUT"}, {"cathode", "$fb"}}, 2.0f, -10.5f, 0},
        };
    case 6: // Hard Diode Clipper (Silicon + Smooth Cap)
        return {
            {"R", "R", "R_cl", "10k", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$OUT"}}, 0.0f, 0.0f, 0},
            {"D", "Diode", "D_h1", "1N4148", "1N4148", "linear", 0.5, {{"anode", "$OUT"}, {"cathode", "0"}}, 4.0f, 3.5f, 90},
            {"D", "Diode", "D_h2", "1N4148", "1N4148", "linear", 0.5, {{"anode", "0"}, {"cathode", "$OUT"}}, 7.0f, 3.5f, 270},
            {"C", "C", "C_cl", "1nF", "", "linear", 0.5, {{"a", "$OUT"}, {"b", "0"}}, 10.0f, 3.5f, 90},
        };
    case 7: // Phase Inverter / Splitter (BJT Cathodyne 0 / 180 deg)
        return {
            {"C", "C", "C_pi", "100nF", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$b"}}, -4.0f, 0.0f, 0},
            {"R", "R", "R_b1", "220k", "", "linear", 0.5, {{"a", "vcc"}, {"b", "$b"}}, -1.5f, -4.5f, 90},
            {"R", "R", "R_b2", "220k", "", "linear", 0.5, {{"a", "$b"}, {"b", "0"}}, -1.5f, 4.5f, 90},
            {"Q", "BJT", "Q_pi", "2N3904", "2N3904", "linear", 0.5, {{"c", "$c"}, {"b", "$b"}, {"e", "$e"}}, 2.5f, 0.0f, 0},
            {"R", "R", "R_c", "10k", "", "linear", 0.5, {{"a", "vcc"}, {"b", "$c"}}, 4.0f, -5.0f, 90},
            {"R", "R", "R_e", "10k", "", "linear", 0.5, {{"a", "$e"}, {"b", "0"}}, 4.0f, 5.0f, 90},
            {"C", "C", "C_inv", "100nF", "", "linear", 0.5, {{"a", "$c"}, {"b", "$OUT"}}, 8.0f, -2.5f, 0},
            {"C", "C", "C_non", "100nF", "", "linear", 0.5, {{"a", "$e"}, {"b", "$OUT_0"}}, 8.0f, 2.5f, 0},
        };
    case 8: // Power Protection: Fuse Resistor + Polarity Diode + Decoupling
        return {
            {"R", "R", "F_10R", "10", "", "linear", 0.5, {{"a", "vcc"}, {"b", "$v_filt"}}, 0.0f, 0.0f, 0},
            {"D", "Diode", "D_prot", "1N4001", "1N4001", "linear", 0.5, {{"anode", "0"}, {"cathode", "$v_filt"}}, 4.0f, 3.5f, 270},
            {"C", "C", "C_bulk", "100uF", "", "linear", 0.5, {{"a", "$v_filt"}, {"b", "0"}}, 7.5f, 3.5f, 90},
            {"C", "C", "C_hf", "100nF", "", "linear", 0.5, {{"a", "$v_filt"}, {"b", "0"}}, 11.0f, 3.5f, 90},
        };
    case 9: // 9V -> 18V / 5V Power Rail Conditioning & Regulator Divider
        return {
            {"R", "R", "R_chg", "100", "", "linear", 0.5, {{"a", "vcc"}, {"b", "$v18"}}, 0.0f, 0.0f, 0},
            {"C", "C", "C_18v", "100uF", "", "linear", 0.5, {{"a", "$v18"}, {"b", "0"}}, 3.5f, 3.5f, 90},
            {"R", "R", "R_5v_hi", "13k", "", "linear", 0.5, {{"a", "$v18"}, {"b", "$v5"}}, 7.0f, 0.0f, 0},
            {"R", "R", "R_5v_lo", "5.1k", "", "linear", 0.5, {{"a", "$v5"}, {"b", "0"}}, 10.0f, 3.5f, 90},
            {"C", "C", "C_5v", "10uF", "", "linear", 0.5, {{"a", "$v5"}, {"b", "0"}}, 13.0f, 3.5f, 90},
        };
    case 10: // 12AX7 Common-Cathode Tube Gain Stage
        return {
            {"R", "R", "R_grid", "1M", "", "linear", 0.5, {{"a", "$IN"}, {"b", "0"}}, -4.0f, 3.5f, 90},
            {"R", "R", "R_stop", "68k", "", "linear", 0.5, {{"a", "$IN"}, {"b", "$g"}}, -1.5f, 0.0f, 0},
            {"V", "Triode", "V_tri", "12AX7", "12AX7", "linear", 0.5, {{"p", "$p"}, {"g", "$g"}, {"k", "$k"}}, 3.5f, 0.0f, 0},
            {"R", "R", "R_plate", "100k", "", "linear", 0.5, {{"a", "vcc"}, {"b", "$p"}}, 5.0f, -5.0f, 90},
            {"R", "R", "R_cath", "1.5k", "", "linear", 0.5, {{"a", "$k"}, {"b", "0"}}, 4.0f, 5.0f, 90},
            {"C", "C", "C_cath", "22uF", "", "linear", 0.5, {{"a", "$k"}, {"b", "0"}}, 7.0f, 5.0f, 90},
            {"C", "C", "C_out", "22nF", "", "linear", 0.5, {{"a", "$p"}, {"b", "$OUT"}}, 9.5f, -2.0f, 0},
        };
    default:
        return {};
    }
}

} // namespace

const std::vector<CircuitTemplate>& circuit_templates() {
    static const std::vector<CircuitTemplate> kTemplates = {
        {"tpl_in_buf", "Input & Anti-Pop", "Utility", "1M pull-down + 22nF coupling + 10k grid/input stopper", 0.0},
        {"tpl_low_cut", "Low-Cut (Tight HPF)", "Filter", "10nF + 100k (~160 Hz) tightens muddy bass before gain", 0.0},
        {"tpl_high_cut", "High-Cut (LPF)", "Filter", "10k + 3.3nF (~4.8 kHz) tames harsh fizz & treble", 0.0},
        {"tpl_fmv_tone", "Marshall 3-Band Tone", "Tone", "Classic FMV Bass / Middle / Treble passive tone stack", 0.0},
        {"tpl_muff_tone", "Big Muff Tilt Tone", "Tone", "Single-knob Bass/Treble scoop tone network", 0.0},
        {"tpl_ts_clip", "TS Soft Clipper", "Clipper", "TL072 non-inverting stage + 1N4148 feedback diodes + Drive", 0.0},
        {"tpl_hard_clip", "Hard Diode Clipper", "Clipper", "10k + anti-parallel 1N4148 clippers + 1nF smoothing cap", 0.0},
        {"tpl_phase_inv", "Phase Inverter (180\xC2\xB0)", "Utility", "BJT cathodyne splitter: inverted & in-phase outputs", 0.0},
        {"tpl_pwr_fuse", "Fuse & Polarity Guard", "Power", "10R fuse resistor + 1N4001 polarity diode + 100uF/100nF", 0.0},
        {"tpl_pwr_18v", "9V->18V / 5V Rail", "Power", "18V headroom rail conditioning + 5V reference tap", 18.0},
        {"tpl_12ax7_stg", "12AX7 Tube Stage", "Tube", "Classic common-cathode 12AX7 triode stage (100k/1.5k)", 250.0},
    };
    return kTemplates;
}

std::string stamp_template_into_project(
    int template_index,
    layout::PsimProject& project,
    SchematicViewport& schematic_viewport,
    float drop_gx,
    float drop_gy,
    const std::string& override_in_net,
    const std::string& override_out_net) {
    const auto& tpls = circuit_templates();
    if (template_index < 0 || static_cast<std::size_t>(template_index) >= tpls.size()) {
        return "";
    }
    const auto parts = build_template_parts(template_index);
    if (parts.empty()) return "";

    const bool sheet_was_empty = project.components.empty();
    const std::string ns = next_unique_namespace(project);

    auto resolve_net = [&](const char* local) -> std::string {
        const std::string s(local);
        if (s == "0" || s == "vcc") return s;
        if (s == "$IN") {
            if (!override_in_net.empty()) return override_in_net;
            return sheet_was_empty ? "in" : (ns + "in");
        }
        if (s == "$OUT") {
            if (!override_out_net.empty()) return override_out_net;
            return sheet_was_empty ? "out" : (ns + "out");
        }
        if (s.starts_with("$")) return ns + s.substr(1);
        return s;
    };

    schematic_viewport.selected_ids.clear();
    std::string first_id;
    for (const auto& tp : parts) {
        const std::string cid = next_unique_id(project, tp.prefix);
        if (first_id.empty()) first_id = cid;

        layout::PsimComponent comp;
        comp.id = cid;
        comp.type = tp.type;
        comp.label = (std::string_view(tp.type) == "Pot") ? tp.label : cid;
        comp.value = tp.value;
        comp.model = tp.model;
        comp.footprint = layout::infer_default_footprint(tp.type, tp.value);
        comp.pot_taper = tp.pot_taper;
        comp.pot_position = tp.pot_pos;
        comp.bjt_polarity = "NPN";
        for (const auto& [pname, lnet] : tp.pins) {
            comp.pins.push_back({pname, resolve_net(lnet)});
        }

        project.components.push_back(std::move(comp));
        schematic_viewport.placements[cid] = SchematicPlacement{
            .gx = drop_gx + tp.dx,
            .gy = drop_gy + tp.dy,
            .rotation = tp.rot,
        };
        schematic_viewport.selected_ids.insert(cid);
    }

    if (tpls[static_cast<std::size_t>(template_index)].recommended_supply_v > 0.0) {
        project.meta.supply_voltage =
            std::max(project.meta.supply_voltage, tpls[static_cast<std::size_t>(template_index)].recommended_supply_v);
    }

    layout::rebuild_psim_nets(project);
    schematic_viewport.selected_component_id = first_id;
    return std::string("Stamped template: ") + tpls[static_cast<std::size_t>(template_index)].name;
}

} // namespace tonegrid::ui
