#include "schematic_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <unordered_set>

#include "board_view.hpp"
#include "circuit_templates.hpp"
#include "component_catalog.hpp"
#include "ic_database.hpp"
#include "theme.hpp"

namespace tonegrid::ui {

namespace {

constexpr float kBaseGridPx = 24.0f;

bool is_gnd(const std::string& n) {
    return n == "0" || n == "GND" || n == "gnd";
}

bool is_vcc(const std::string& n) {
    return n == "vcc" || n == "VCC" || n == "V+" || n == "v+";
}

bool is_in(const std::string& n) {
    return n == "in" || n == "IN";
}

bool is_out(const std::string& n) {
    return n == "out" || n == "OUT";
}

bool is_power_or_gnd(const std::string& n) {
    return is_gnd(n) || is_vcc(n);
}

ImVec2 rotate_local(float lx, float ly, int rot_deg) {
    switch (((rot_deg % 360) + 360) % 360) {
    case 90:  return ImVec2(-ly, lx);
    case 180: return ImVec2(-lx, -ly);
    case 270: return ImVec2(ly, -lx);
    default:  return ImVec2(lx, ly);
    }
}

// Local pin offsets in schematic grid units relative to component center.
ImVec2 component_pin_local_offset(
    const layout::PsimComponent& comp,
    std::size_t pin_idx) {
    const std::size_t n = comp.pins.size();
    const std::string& pname = (pin_idx < n) ? comp.pins[pin_idx].pin_name : "";

    if (comp.type == "R" || comp.type == "C" || comp.type == "Diode") {
        return (pin_idx == 0) ? ImVec2(-2.0f, 0.0f) : ImVec2(2.0f, 0.0f);
    }
    if (comp.type == "Pot") {
        if (pname == "cw" || pname == "3") return ImVec2(-2.0f, 0.0f);
        if (pname == "ccw" || pname == "1") return ImVec2(2.0f, 0.0f);
        if (pname == "wiper" || pname == "2") return ImVec2(0.0f, -2.0f);
        if (pin_idx == 0) return ImVec2(-2.0f, 0.0f);
        if (pin_idx == 1) return ImVec2(0.0f, -2.0f);
        return ImVec2(2.0f, 0.0f);
    }
    if (comp.type == "OpAmp" || comp.type == "IC") {
        if (n <= 3) {
            if (pname == "in_pos" || pname == "3" || pname == "5") return ImVec2(-2.0f, -1.0f);
            if (pname == "in_neg" || pname == "2" || pname == "6") return ImVec2(-2.0f, 1.0f);
            if (pname == "out" || pname == "1" || pname == "7") return ImVec2(2.0f, 0.0f);
            if (pin_idx == 0) return ImVec2(-2.0f, -1.0f);
            if (pin_idx == 1) return ImVec2(-2.0f, 1.0f);
            return ImVec2(2.0f, 0.0f);
        }
        // Multi-pin IC (e.g. DIP-8): pins 0..3 on left, 4..7 on right
        const std::size_t half = (n + 1) / 2;
        if (pin_idx < half) {
            return ImVec2(-2.0f, -1.5f + static_cast<float>(pin_idx) * 1.0f);
        }
        const std::size_t ridx = n - 1 - pin_idx;
        return ImVec2(2.0f, -1.5f + static_cast<float>(ridx) * 1.0f);
    }
    if (comp.type == "BJT" || comp.type == "Bjt") {
        if (pname == "b") return ImVec2(-2.0f, 0.0f);
        if (pname == "c") return ImVec2(1.0f, -2.0f);
        if (pname == "e") return ImVec2(1.0f, 2.0f);
        if (pin_idx == 0) return ImVec2(1.0f, -2.0f);
        if (pin_idx == 1) return ImVec2(-2.0f, 0.0f);
        return ImVec2(1.0f, 2.0f);
    }
    if (comp.type == "JFET" || comp.type == "Jfet") {
        if (pname == "g") return ImVec2(-2.0f, 0.0f);
        if (pname == "d") return ImVec2(1.0f, -2.0f);
        if (pname == "s") return ImVec2(1.0f, 2.0f);
        if (pin_idx == 0) return ImVec2(1.0f, -2.0f);
        if (pin_idx == 1) return ImVec2(-2.0f, 0.0f);
        return ImVec2(1.0f, 2.0f);
    }
    if (comp.type == "Triode") {
        if (pname == "g") return ImVec2(-2.0f, 0.0f);
        if (pname == "p") return ImVec2(0.0f, -2.0f);
        if (pname == "k") return ImVec2(0.0f, 2.0f);
        if (pin_idx == 0) return ImVec2(0.0f, -2.0f);
        if (pin_idx == 1) return ImVec2(-2.0f, 0.0f);
        return ImVec2(0.0f, 2.0f);
    }
    return ImVec2(static_cast<float>(pin_idx) * 2.0f - 1.0f, 0.0f);
}

ImVec2 grid_to_screen(ImVec2 origin, float gx, float gy, float grid_px) {
    return ImVec2(origin.x + gx * grid_px, origin.y + gy * grid_px);
}

ImVec2 screen_to_grid(ImVec2 origin, ImVec2 screen, float grid_px) {
    return ImVec2((screen.x - origin.x) / grid_px, (screen.y - origin.y) / grid_px);
}

float seg_dist(ImVec2 p, ImVec2 a, ImVec2 b) {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float wx = p.x - a.x;
    const float wy = p.y - a.y;
    const float l2 = vx * vx + vy * vy;
    const float t = (l2 > 1e-5f) ? std::clamp((wx * vx + wy * vy) / l2, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p.x - (a.x + t * vx), p.y - (a.y + t * vy));
}

std::string make_unique_net_name(const layout::PsimProject& project) {
    std::unordered_set<std::string> used;
    for (const auto& c : project.components) {
        for (const auto& p : c.pins) {
            if (!p.net_name.empty()) used.insert(p.net_name);
        }
    }
    for (int i = 1; i < 10000; ++i) {
        std::string cand = "n" + std::to_string(i);
        if (!used.contains(cand)) return cand;
    }
    return "n_wire";
}

// Connects two pins in `project` by merging their nets cleanly.
bool connect_two_pins(
    layout::PsimProject& project,
    const std::string& comp_a,
    std::size_t pin_a,
    const std::string& comp_b,
    std::size_t pin_b,
    std::string& out_net_name) {
    if (comp_a == comp_b && pin_a == pin_b) return false;

    layout::PsimComponent* ca = nullptr;
    layout::PsimComponent* cb = nullptr;
    for (auto& c : project.components) {
        if (c.id == comp_a) ca = &c;
        if (c.id == comp_b) cb = &c;
    }
    if (!ca || !cb || pin_a >= ca->pins.size() || pin_b >= cb->pins.size()) return false;

    const std::string na = ca->pins[pin_a].net_name;
    const std::string nb = cb->pins[pin_b].net_name;

    auto priority = [](const std::string& n) -> int {
        if (n.empty()) return 0;
        if (is_gnd(n)) return 5;
        if (is_vcc(n)) return 4;
        if (is_in(n) || is_out(n)) return 3;
        return 2;
    };

    std::string target_net;
    std::string merge_from;
    if (na.empty() && nb.empty()) {
        target_net = make_unique_net_name(project);
    } else if (priority(na) >= priority(nb)) {
        target_net = na;
        merge_from = nb;
    } else {
        target_net = nb;
        merge_from = na;
    }

    ca->pins[pin_a].net_name = target_net;
    cb->pins[pin_b].net_name = target_net;

    // If both pins already belonged to distinct non-empty non-special nets, merge the whole old net.
    if (!merge_from.empty() && merge_from != target_net &&
        !is_power_or_gnd(merge_from) && !is_in(merge_from) && !is_out(merge_from)) {
        for (auto& c : project.components) {
            for (auto& p : c.pins) {
                if (p.net_name == merge_from) {
                    p.net_name = target_net;
                }
            }
        }
    }

    layout::rebuild_psim_nets(project);
    out_net_name = target_net;
    return true;
}

void draw_gnd_symbol(ImDrawList* dl, ImVec2 tip, float s, ImU32 col) {
    const float stem = 10.0f * s;
    const ImVec2 base(tip.x, tip.y + stem);
    dl->AddLine(tip, base, col, 1.8f * s);
    dl->AddLine(ImVec2(base.x - 9.0f * s, base.y), ImVec2(base.x + 9.0f * s, base.y), col, 2.0f * s);
    dl->AddLine(ImVec2(base.x - 5.8f * s, base.y + 4.0f * s), ImVec2(base.x + 5.8f * s, base.y + 4.0f * s), col, 1.8f * s);
    dl->AddLine(ImVec2(base.x - 2.6f * s, base.y + 8.0f * s), ImVec2(base.x + 2.6f * s, base.y + 8.0f * s), col, 1.6f * s);
}

void draw_vcc_symbol(ImDrawList* dl, ImVec2 tip, float s, ImU32 col, double supply_v) {
    const float stem = 12.0f * s;
    const ImVec2 top(tip.x, tip.y - stem);
    dl->AddLine(tip, top, col, 1.8f * s);
    dl->AddLine(ImVec2(top.x - 7.0f * s, top.y), ImVec2(top.x + 7.0f * s, top.y), col, 2.2f * s);
    char lbl[24];
    std::snprintf(lbl, sizeof(lbl), "+%.0fV", supply_v);
    const ImVec2 ts = ImGui::CalcTextSize(lbl);
    dl->AddText(ImVec2(top.x - ts.x * 0.5f, top.y - ts.y - 2.0f), col, lbl);
}

void draw_port_flag(ImDrawList* dl, ImVec2 tip, float s, bool is_input, bool paper_mode) {
    const ImU32 bg = is_input ? IM_COL32(22, 163, 74, 245) : IM_COL32(217, 119, 6, 245);
    const ImU32 border = paper_mode ? IM_COL32(20, 24, 32, 200) : IM_COL32(245, 247, 250, 210);
    const char* txt = is_input ? "IN" : "OUT";
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    const float w = ts.x + 12.0f;
    const float h = ts.y + 4.0f;
    const float dir = is_input ? -1.0f : 1.0f;
    const float stem = 14.0f * s;
    const ImVec2 edge(tip.x + dir * stem, tip.y);
    dl->AddLine(tip, edge, bg, 2.2f * s);
    const ImVec2 r0 = is_input ? ImVec2(edge.x - w, edge.y - h * 0.5f) : ImVec2(edge.x, edge.y - h * 0.5f);
    const ImVec2 r1(r0.x + w, r0.y + h);
    dl->AddRectFilled(r0, r1, bg, 4.0f);
    dl->AddRect(r0, r1, border, 4.0f, 0, 1.2f);
    dl->AddText(ImVec2(r0.x + 6.0f, r0.y + 2.0f), IM_COL32(255, 255, 255, 255), txt);
}

void draw_schematic_symbol(
    ImDrawList* dl,
    const layout::PsimComponent& comp,
    ImVec2 center,
    int rotation,
    float grid_px,
    float z,
    ImU32 ink,
    ImU32 accent,
    bool paper_mode) {
    auto pt = [&](float lx, float ly) -> ImVec2 {
        const ImVec2 r = rotate_local(lx, ly, rotation);
        return ImVec2(center.x + r.x * grid_px, center.y + r.y * grid_px);
    };

    const float lw = std::max(1.4f, 2.0f * z);

    if (comp.type == "R") {
        // Classic IEEE zig-zag resistor from (-2,0) to (+2,0)
        dl->AddLine(pt(-2.0f, 0.0f), pt(-1.1f, 0.0f), ink, lw);
        dl->AddLine(pt(1.1f, 0.0f), pt(2.0f, 0.0f), ink, lw);
        const float xs[] = {-1.1f, -0.92f, -0.55f, -0.18f, 0.18f, 0.55f, 0.92f, 1.1f};
        const float ys[] = {0.0f, -0.42f, 0.42f, -0.42f, 0.42f, -0.42f, 0.42f, 0.0f};
        for (int i = 0; i < 7; ++i) {
            dl->AddLine(pt(xs[i], ys[i]), pt(xs[i + 1], ys[i + 1]), ink, lw);
        }
    } else if (comp.type == "C") {
        // Parallel plates (with + marker for electrolytic)
        const std::string fp = infer_footprint("C", comp.value);
        dl->AddLine(pt(-2.0f, 0.0f), pt(-0.26f, 0.0f), ink, lw);
        dl->AddLine(pt(0.26f, 0.0f), pt(2.0f, 0.0f), ink, lw);
        dl->AddLine(pt(-0.26f, -0.78f), pt(-0.26f, 0.78f), ink, lw * 1.25f);
        dl->AddLine(pt(0.26f, -0.78f), pt(0.26f, 0.78f), ink, lw * 1.25f);
        if (fp == "ELECTROLYTIC") {
            const ImVec2 pplus = pt(-0.78f, -0.55f);
            dl->AddLine(ImVec2(pplus.x - 3.5f * z, pplus.y), ImVec2(pplus.x + 3.5f * z, pplus.y), accent, 1.5f * z);
            dl->AddLine(ImVec2(pplus.x, pplus.y - 3.5f * z), ImVec2(pplus.x, pplus.y + 3.5f * z), accent, 1.5f * z);
        }
    } else if (comp.type == "Diode") {
        const std::string fp = infer_footprint("Diode", comp.value);
        dl->AddLine(pt(-2.0f, 0.0f), pt(-0.55f, 0.0f), ink, lw);
        dl->AddLine(pt(0.55f, 0.0f), pt(2.0f, 0.0f), ink, lw);
        const ImVec2 t0 = pt(-0.55f, -0.62f);
        const ImVec2 t1 = pt(-0.55f, 0.62f);
        const ImVec2 t2 = pt(0.55f, 0.0f);
        const ImU32 fill = (fp == "LED-5MM")
                               ? IM_COL32(239, 68, 68, 85)
                               : (paper_mode ? IM_COL32(28, 34, 48, 38) : IM_COL32(180, 195, 225, 42));
        dl->AddTriangleFilled(t0, t1, t2, fill);
        dl->AddTriangle(t0, t1, t2, ink, lw);
        dl->AddLine(pt(0.55f, -0.65f), pt(0.55f, 0.65f), ink, lw * 1.2f);
        if (fp == "LED-5MM") {
            const ImU32 led_col = IM_COL32(220, 38, 38, 235);
            dl->AddLine(pt(-0.1f, -0.78f), pt(0.45f, -1.30f), led_col, 1.6f * z);
            dl->AddLine(pt(0.32f, -0.62f), pt(0.86f, -1.14f), led_col, 1.6f * z);
        }
    } else if (comp.type == "Pot") {
        // Resistor zig-zag + wiper arrow from top (0,-2)
        dl->AddLine(pt(-2.0f, 0.0f), pt(-1.1f, 0.0f), ink, lw);
        dl->AddLine(pt(1.1f, 0.0f), pt(2.0f, 0.0f), ink, lw);
        const float xs[] = {-1.1f, -0.92f, -0.55f, -0.18f, 0.18f, 0.55f, 0.92f, 1.1f};
        const float ys[] = {0.0f, -0.40f, 0.40f, -0.40f, 0.40f, -0.40f, 0.40f, 0.0f};
        for (int i = 0; i < 7; ++i) {
            dl->AddLine(pt(xs[i], ys[i]), pt(xs[i + 1], ys[i + 1]), ink, lw);
        }
        dl->AddLine(pt(0.0f, -2.0f), pt(0.0f, -0.45f), accent, lw);
        dl->AddTriangleFilled(pt(0.0f, -0.35f), pt(-0.30f, -0.82f), pt(0.30f, -0.82f), accent);
    } else if (comp.type == "OpAmp" || comp.type == "IC") {
        if (comp.pins.size() <= 3) {
            // Classic Op-Amp triangle
            const ImVec2 a = pt(-1.35f, -1.55f);
            const ImVec2 b = pt(-1.35f, 1.55f);
            const ImVec2 c = pt(1.45f, 0.0f);
            const ImU32 fill = paper_mode ? IM_COL32(255, 254, 248, 235) : IM_COL32(24, 28, 40, 235);
            dl->AddTriangleFilled(a, b, c, fill);
            dl->AddTriangle(a, b, c, ink, lw * 1.1f);
            dl->AddLine(pt(-2.0f, -1.0f), pt(-1.35f, -1.0f), ink, lw);
            dl->AddLine(pt(-2.0f, 1.0f), pt(-1.35f, 1.0f), ink, lw);
            dl->AddLine(pt(1.45f, 0.0f), pt(2.0f, 0.0f), ink, lw);
            // + and - markings
            const ImVec2 p_pos = pt(-0.92f, -0.95f);
            const ImVec2 p_neg = pt(-0.92f, 0.95f);
            dl->AddLine(ImVec2(p_pos.x - 4.0f * z, p_pos.y), ImVec2(p_pos.x + 4.0f * z, p_pos.y), ink, 1.6f * z);
            dl->AddLine(ImVec2(p_pos.x, p_pos.y - 4.0f * z), ImVec2(p_pos.x, p_pos.y + 4.0f * z), ink, 1.6f * z);
            dl->AddLine(ImVec2(p_neg.x - 4.0f * z, p_neg.y), ImVec2(p_neg.x + 4.0f * z, p_neg.y), ink, 1.6f * z);
        } else {
            // Rectangular IC box for DIP-8 multi-pin components
            const ImVec2 b0 = pt(-1.35f, -2.0f);
            const ImVec2 b1 = pt(1.35f, 2.0f);
            const ImVec2 rmin(std::min(b0.x, b1.x), std::min(b0.y, b1.y));
            const ImVec2 rmax(std::max(b0.x, b1.x), std::max(b0.y, b1.y));
            const ImU32 fill = paper_mode ? IM_COL32(252, 251, 246, 240) : IM_COL32(24, 28, 40, 240);
            dl->AddRectFilled(rmin, rmax, fill, 4.0f);
            dl->AddRect(rmin, rmax, ink, 4.0f, 0, lw);
            for (std::size_t i = 0; i < comp.pins.size(); ++i) {
                const ImVec2 off = component_pin_local_offset(comp, i);
                const ImVec2 p_ext = pt(off.x, off.y);
                const ImVec2 p_edge = pt(off.x < 0.0f ? -1.35f : 1.35f, off.y);
                dl->AddLine(p_ext, p_edge, ink, lw);
            }
        }
    } else if (comp.type == "BJT" || comp.type == "Bjt") {
        // Transistor circle + base bar + collector & emitter legs + polarity arrow
        const ImU32 fill = paper_mode ? IM_COL32(255, 254, 248, 225) : IM_COL32(24, 28, 40, 225);
        dl->AddCircleFilled(center, 1.25f * grid_px, fill, 24);
        dl->AddCircle(center, 1.25f * grid_px, ink, 24, lw);
        dl->AddLine(pt(-2.0f, 0.0f), pt(-0.45f, 0.0f), ink, lw);
        dl->AddLine(pt(-0.45f, -0.82f), pt(-0.45f, 0.82f), ink, lw * 1.4f);
        dl->AddLine(pt(-0.45f, -0.35f), pt(1.0f, -1.15f), ink, lw);
        dl->AddLine(pt(1.0f, -1.15f), pt(1.0f, -2.0f), ink, lw);
        dl->AddLine(pt(-0.45f, 0.35f), pt(1.0f, 1.15f), ink, lw);
        dl->AddLine(pt(1.0f, 1.15f), pt(1.0f, 2.0f), ink, lw);
        // Emitter arrow
        const bool is_pnp = (comp.bjt_polarity == "PNP" || comp.bjt_polarity == "pnp");
        if (!is_pnp) {
            dl->AddTriangleFilled(pt(0.85f, 1.06f), pt(0.25f, 0.98f), pt(0.50f, 0.56f), ink);
        } else {
            dl->AddTriangleFilled(pt(-0.20f, 0.48f), pt(0.42f, 0.58f), pt(0.18f, 0.98f), ink);
        }
    } else if (comp.type == "JFET" || comp.type == "Jfet") {
        const ImU32 fill = paper_mode ? IM_COL32(255, 254, 248, 225) : IM_COL32(24, 28, 40, 225);
        dl->AddCircleFilled(center, 1.25f * grid_px, fill, 24);
        dl->AddCircle(center, 1.25f * grid_px, ink, 24, lw);
        dl->AddLine(pt(-2.0f, 0.0f), pt(-0.35f, 0.0f), ink, lw);
        dl->AddTriangleFilled(pt(-0.35f, 0.0f), pt(-0.90f, -0.28f), pt(-0.90f, 0.28f), ink);
        dl->AddLine(pt(-0.25f, -0.90f), pt(-0.25f, 0.90f), ink, lw * 1.4f);
        dl->AddLine(pt(-0.25f, -0.75f), pt(1.0f, -0.75f), ink, lw);
        dl->AddLine(pt(1.0f, -0.75f), pt(1.0f, -2.0f), ink, lw);
        dl->AddLine(pt(-0.25f, 0.75f), pt(1.0f, 0.75f), ink, lw);
        dl->AddLine(pt(1.0f, 0.75f), pt(1.0f, 2.0f), ink, lw);
    } else if (comp.type == "Triode") {
        // Classic IEEE Vacuum Tube Triode symbol: glass envelope circle + plate bar + dashed grid + cathode
        const ImU32 glow = paper_mode ? IM_COL32(245, 158, 11, 48) : IM_COL32(251, 146, 60, 42);
        dl->AddCircleFilled(center, 1.38f * grid_px, glow, 28);
        dl->AddCircle(center, 1.38f * grid_px, ink, 28, lw);
        // Plate (top): vertical lead + horizontal plate bar
        dl->AddLine(pt(0.0f, -2.0f), pt(0.0f, -0.62f), ink, lw);
        dl->AddLine(pt(-0.62f, -0.62f), pt(0.62f, -0.62f), ink, lw * 1.45f);
        // Control grid (left): dashed horizontal grid line
        dl->AddLine(pt(-2.0f, 0.0f), pt(-0.68f, 0.0f), ink, lw);
        dl->AddLine(pt(-0.55f, 0.0f), pt(-0.22f, 0.0f), ink, lw);
        dl->AddLine(pt(-0.08f, 0.0f), pt(0.25f, 0.0f), ink, lw);
        dl->AddLine(pt(0.38f, 0.0f), pt(0.65f, 0.0f), ink, lw);
        // Cathode (bottom): bent cathode bracket + lead down
        dl->AddLine(pt(-0.55f, 0.65f), pt(0.55f, 0.65f), ink, lw * 1.25f);
        dl->AddLine(pt(-0.55f, 0.65f), pt(-0.72f, 0.88f), ink, lw);
        dl->AddLine(pt(0.55f, 0.65f), pt(0.72f, 0.88f), ink, lw);
        dl->AddLine(pt(0.0f, 0.65f), pt(0.0f, 2.0f), ink, lw);
    } else {
        dl->AddRect(pt(-1.0f, -0.7f), pt(1.0f, 0.7f), ink, 3.0f, 0, lw);
    }
}

} // namespace

void auto_arrange_schematic(
    const layout::PsimProject& project,
    SchematicViewport& viewport) {
    viewport.placements.clear();
    if (project.components.empty()) {
        viewport.needs_auto_fit = true;
        return;
    }

    const std::size_t n = project.components.size();

    // 1. Build net -> component adjacency (ignoring GND and VCC so signal flows cleanly left -> right)
    std::unordered_map<std::string, std::vector<std::size_t>> net_to_comps;
    for (std::size_t i = 0; i < n; ++i) {
        for (const auto& p : project.components[i].pins) {
            if (!p.net_name.empty() && !is_power_or_gnd(p.net_name)) {
                net_to_comps[p.net_name].push_back(i);
            }
        }
    }

    // 2. BFS topological depth from "in"
    std::vector<int> depth(n, -1);
    std::queue<std::size_t> q;
    auto seed_net = [&](const std::string& net_name) {
        if (auto it = net_to_comps.find(net_name); it != net_to_comps.end()) {
            for (std::size_t idx : it->second) {
                if (depth[idx] < 0) {
                    depth[idx] = 0;
                    q.push(idx);
                }
            }
        }
    };
    seed_net(project.meta.input_net.empty() ? "in" : project.meta.input_net);
    if (q.empty() && n > 0) {
        depth[0] = 0;
        q.push(0);
    }

    while (!q.empty()) {
        const std::size_t u = q.front();
        q.pop();
        for (const auto& p : project.components[u].pins) {
            if (p.net_name.empty() || is_power_or_gnd(p.net_name)) continue;
            auto it = net_to_comps.find(p.net_name);
            if (it == net_to_comps.end()) continue;
            for (std::size_t v : it->second) {
                if (depth[v] < 0) {
                    depth[v] = depth[u] + 1;
                    q.push(v);
                }
            }
        }
    }

    // Assign any disconnected components sequentially after max depth
    int max_d = 0;
    for (int d : depth) max_d = std::max(max_d, d);
    for (std::size_t i = 0; i < n; ++i) {
        if (depth[i] < 0) {
            depth[i] = ++max_d;
        }
    }

    // Group components by column depth
    std::map<int, std::vector<std::size_t>> cols;
    for (std::size_t i = 0; i < n; ++i) {
        cols[depth[i]].push_back(i);
    }

    // Place components cleanly:
    // - Series signal components & active devices along the center spine (y = 0, -6, ...)
    // - Shunt-to-GND 2-pin components (pull-downs, clipping diodes, shunt caps) vertical below the spine!
    constexpr float kColSpacing = 8.0f;
    constexpr float kRowSpacing = 6.5f;

    int col_idx = 0;
    for (auto& [d, list] : cols) {
        std::vector<std::size_t> spine;
        std::vector<std::size_t> shunts_gnd;
        std::vector<std::size_t> shunts_vcc;

        for (std::size_t ci : list) {
            const auto& comp = project.components[ci];
            bool touches_gnd = false;
            bool touches_vcc = false;
            for (const auto& p : comp.pins) {
                if (is_gnd(p.net_name)) touches_gnd = true;
                if (is_vcc(p.net_name)) touches_vcc = true;
            }
            if (comp.pins.size() == 2 && touches_gnd && !touches_vcc) {
                shunts_gnd.push_back(ci);
            } else if (comp.pins.size() == 2 && touches_vcc && !touches_gnd) {
                shunts_vcc.push_back(ci);
            } else {
                spine.push_back(ci);
            }
        }

        const float base_x = static_cast<float>(col_idx) * kColSpacing;

        // Spine components centered vertically
        const float spine_y0 = -0.5f * static_cast<float>(std::max<std::size_t>(1, spine.size()) - 1) * kRowSpacing;
        for (std::size_t k = 0; k < spine.size(); ++k) {
            const auto& comp = project.components[spine[k]];
            viewport.placements[comp.id] = SchematicPlacement{
                .gx = base_x,
                .gy = spine_y0 + static_cast<float>(k) * kRowSpacing,
                .rotation = 0,
            };
        }

        // Pull-up to VCC components placed vertically above spine
        for (std::size_t k = 0; k < shunts_vcc.size(); ++k) {
            const auto& comp = project.components[shunts_vcc[k]];
            // Orient so VCC pin is at top (pin 0 at top => rot 90; pin 1 at top => rot 270)
            const int rot = (comp.pins.size() >= 2 && is_vcc(comp.pins[0].net_name)) ? 90 : 270;
            viewport.placements[comp.id] = SchematicPlacement{
                .gx = base_x + static_cast<float>(k) * 3.5f,
                .gy = spine_y0 - 6.0f,
                .rotation = rot,
            };
        }

        // Shunt-to-GND components placed vertically below spine (staggered horizontally so labels never collide)
        const float below_y = (spine.empty() ? 0.0f : (spine_y0 + static_cast<float>(spine.size() - 1) * kRowSpacing)) + 6.0f;
        for (std::size_t k = 0; k < shunts_gnd.size(); ++k) {
            const auto& comp = project.components[shunts_gnd[k]];
            // Orient so GND pin is at bottom (pin 1 at bottom => rot 90; pin 0 at bottom => rot 270)
            const int rot = (comp.pins.size() >= 2 && is_gnd(comp.pins[1].net_name)) ? 90 : 270;
            const float x_off = (static_cast<float>(k) - 0.5f * static_cast<float>(shunts_gnd.size() - 1)) * 3.5f;
            viewport.placements[comp.id] = SchematicPlacement{
                .gx = base_x + x_off,
                .gy = below_y,
                .rotation = rot,
            };
        }

        ++col_idx;
    }

    viewport.needs_auto_fit = true;
}

SchematicEditResult draw_interactive_schematic_canvas(
    layout::PsimProject& project,
    SchematicViewport& viewport,
    ImVec2 canvas_size,
    const std::function<void()>& on_before_mutate,
    const SchematicTelemetryOverlay* telemetry) {
    SchematicEditResult edit{};
    canvas_size.x = std::max(240.0f, canvas_size.x);
    canvas_size.y = std::max(200.0f, canvas_size.y);

    auto notify_undo = [&]() {
        if (on_before_mutate) on_before_mutate();
    };

    auto sync_primary_sel = [&]() {
        // Keep primary selected_component_id consistent with selected_ids
        if (!viewport.selected_component_id.empty() && !viewport.selected_ids.contains(viewport.selected_component_id)) {
            viewport.selected_ids.insert(viewport.selected_component_id);
        }
        // Prune deleted IDs
        std::unordered_set<std::string> valid_ids;
        for (const auto& c : project.components) valid_ids.insert(c.id);
        for (auto it = viewport.selected_ids.begin(); it != viewport.selected_ids.end();) {
            if (!valid_ids.contains(*it)) it = viewport.selected_ids.erase(it);
            else ++it;
        }
        if (!valid_ids.contains(viewport.selected_component_id)) {
            viewport.selected_component_id = viewport.selected_ids.empty() ? "" : *viewport.selected_ids.begin();
        }
    };
    sync_primary_sel();

    auto make_unique_comp_id = [&](const std::string& raw_id) -> std::string {
        std::string prefix;
        for (char ch : raw_id) {
            if (std::isalpha(static_cast<unsigned char>(ch))) prefix.push_back(ch);
            else break;
        }
        if (prefix.empty()) prefix = "X";
        std::unordered_set<std::string> used;
        for (const auto& c : project.components) used.insert(c.id);
        for (int i = 1; i < 10000; ++i) {
            std::string cand = prefix + std::to_string(i);
            if (!used.contains(cand)) return cand;
        }
        return prefix + "99";
    };

    auto copy_selection_to_clipboard = [&]() -> std::size_t {
        if (viewport.selected_ids.empty()) return 0;
        viewport.clipboard.clear();
        float sum_x = 0.0f, sum_y = 0.0f;
        int cnt = 0;
        for (const auto& c : project.components) {
            if (!viewport.selected_ids.contains(c.id)) continue;
            if (auto it = viewport.placements.find(c.id); it != viewport.placements.end()) {
                sum_x += it->second.gx;
                sum_y += it->second.gy;
                ++cnt;
            }
        }
        const float cx = (cnt > 0) ? (sum_x / static_cast<float>(cnt)) : 0.0f;
        const float cy = (cnt > 0) ? (sum_y / static_cast<float>(cnt)) : 0.0f;
        for (const auto& c : project.components) {
            if (!viewport.selected_ids.contains(c.id)) continue;
            const auto pl = viewport.placements.contains(c.id) ? viewport.placements[c.id] : SchematicPlacement{};
            viewport.clipboard.push_back(SchematicClipboardItem{
                .comp = c,
                .rel_gx = std::round(pl.gx - cx),
                .rel_gy = std::round(pl.gy - cy),
                .rotation = pl.rotation,
            });
        }
        return viewport.clipboard.size();
    };

    auto paste_clipboard_at = [&](float center_gx, float center_gy) -> std::size_t {
        if (viewport.clipboard.empty()) return 0;
        notify_undo();

        // Build unique net remapping for internal nets (keep 0 and vcc global; remap other nets so copy is isolated)
        std::unordered_map<std::string, std::string> net_remap;
        std::unordered_set<std::string> existing_nets;
        for (const auto& c : project.components) {
            for (const auto& p : c.pins) existing_nets.insert(p.net_name);
        }
        int cp_seq = 1;
        auto remap_net = [&](const std::string& net) -> std::string {
            if (net.empty() || is_gnd(net) || is_vcc(net)) return net;
            if (auto it = net_remap.find(net); it != net_remap.end()) return it->second;
            while (true) {
                std::string cand = "cp" + std::to_string(cp_seq++) + "_" + net;
                if (!existing_nets.contains(cand)) {
                    existing_nets.insert(cand);
                    net_remap[net] = cand;
                    return cand;
                }
            }
        };

        viewport.selected_ids.clear();
        std::string first_id;
        for (const auto& item : viewport.clipboard) {
            layout::PsimComponent nc = item.comp;
            nc.id = make_unique_comp_id(item.comp.id);
            if (nc.type != "Pot") nc.label = nc.id;
            for (auto& p : nc.pins) {
                p.net_name = remap_net(p.net_name);
            }
            if (first_id.empty()) first_id = nc.id;
            viewport.placements[nc.id] = SchematicPlacement{
                .gx = std::round(center_gx + item.rel_gx),
                .gy = std::round(center_gy + item.rel_gy),
                .rotation = item.rotation,
            };
            viewport.selected_ids.insert(nc.id);
            project.components.push_back(std::move(nc));
        }
        viewport.selected_component_id = first_id;
        layout::rebuild_psim_nets(project);
        edit.project_mutated = true;
        return viewport.clipboard.size();
    };

    auto delete_selection = [&]() -> std::size_t {
        if (viewport.selected_ids.empty()) return 0;
        notify_undo();
        const std::size_t count = viewport.selected_ids.size();
        const std::string first_del = *viewport.selected_ids.begin();
        project.components.erase(
            std::remove_if(project.components.begin(), project.components.end(),
                           [&](const layout::PsimComponent& c) { return viewport.selected_ids.contains(c.id); }),
            project.components.end());
        for (const auto& id : viewport.selected_ids) {
            viewport.placements.erase(id);
        }
        viewport.selected_ids.clear();
        viewport.selected_component_id.clear();
        layout::rebuild_psim_nets(project);
        edit.deleted_component_id = first_del;
        edit.project_mutated = true;
        return count;
    };

    auto rotate_selection = [&]() -> std::size_t {
        if (viewport.selected_ids.empty()) return 0;
        notify_undo();
        std::size_t count = 0;
        for (const auto& id : viewport.selected_ids) {
            if (auto it = viewport.placements.find(id); it != viewport.placements.end()) {
                it->second.rotation = (it->second.rotation + 90) % 360;
                ++count;
            }
        }
        return count;
    };

    auto replace_selection_with_template = [&](int tpl_idx) {
        if (viewport.selected_ids.empty()) return;
        // Compute bounding center and detect external entry (leftmost) & exit (rightmost) nets!
        float sum_x = 0.0f, sum_y = 0.0f;
        int cnt = 0;
        float leftmost_x = 1e9f, rightmost_x = -1e9f;
        std::string entry_net;
        std::string exit_net;

        // Count which nets are purely internal to the selected set vs external
        std::unordered_map<std::string, int> total_net_uses;
        std::unordered_map<std::string, int> sel_net_uses;
        for (const auto& c : project.components) {
            const bool in_sel = viewport.selected_ids.contains(c.id);
            for (const auto& p : c.pins) {
                if (p.net_name.empty() || is_power_or_gnd(p.net_name)) continue;
                ++total_net_uses[p.net_name];
                if (in_sel) ++sel_net_uses[p.net_name];
            }
        }

        for (const auto& c : project.components) {
            if (!viewport.selected_ids.contains(c.id)) continue;
            const auto pl = viewport.placements.contains(c.id) ? viewport.placements[c.id] : SchematicPlacement{};
            sum_x += pl.gx;
            sum_y += pl.gy;
            ++cnt;
            for (const auto& p : c.pins) {
                if (p.net_name.empty() || is_power_or_gnd(p.net_name)) continue;
                const bool is_boundary = (total_net_uses[p.net_name] > sel_net_uses[p.net_name]) ||
                                         is_in(p.net_name) || is_out(p.net_name);
                if (!is_boundary) continue;
                if (is_in(p.net_name) || pl.gx < leftmost_x) {
                    leftmost_x = pl.gx;
                    entry_net = p.net_name;
                }
                if (is_out(p.net_name) || (pl.gx >= rightmost_x && p.net_name != entry_net)) {
                    rightmost_x = pl.gx;
                    exit_net = p.net_name;
                }
            }
        }
        const float cx = (cnt > 0) ? std::round(sum_x / static_cast<float>(cnt)) : 0.0f;
        const float cy = (cnt > 0) ? std::round(sum_y / static_cast<float>(cnt)) : 0.0f;

        notify_undo();
        project.components.erase(
            std::remove_if(project.components.begin(), project.components.end(),
                           [&](const layout::PsimComponent& c) { return viewport.selected_ids.contains(c.id); }),
            project.components.end());
        for (const auto& id : viewport.selected_ids) {
            viewport.placements.erase(id);
        }
        viewport.selected_ids.clear();
        viewport.selected_component_id.clear();

        edit.status_message = stamp_template_into_project(
            tpl_idx, project, viewport, cx, cy, entry_net, exit_net);
        edit.project_mutated = true;
    };

    // Ensure every component in project has a placement entry
    bool any_missing = false;
    for (const auto& c : project.components) {
        if (!viewport.placements.contains(c.id)) {
            any_missing = true;
            break;
        }
    }
    if (any_missing) {
        if (viewport.placements.empty()) {
            auto_arrange_schematic(project, viewport);
        } else {
            float max_gx = 0.0f;
            for (const auto& [_, pl] : viewport.placements) max_gx = std::max(max_gx, pl.gx);
            for (const auto& c : project.components) {
                if (!viewport.placements.contains(c.id)) {
                    max_gx += 6.0f;
                    viewport.placements[c.id] = {max_gx, 0.0f, 0};
                }
            }
        }
    }

    // Auto-fit camera to show the entire schematic cleanly
    if (viewport.needs_auto_fit && !project.components.empty()) {
        float min_gx = 1e9f, max_gx = -1e9f, min_gy = 1e9f, max_gy = -1e9f;
        for (const auto& c : project.components) {
            const auto& pl = viewport.placements[c.id];
            min_gx = std::min(min_gx, pl.gx - 3.5f);
            max_gx = std::max(max_gx, pl.gx + 3.5f);
            min_gy = std::min(min_gy, pl.gy - 3.5f);
            max_gy = std::max(max_gy, pl.gy + 3.5f);
        }
        const float span_w = std::max(10.0f, max_gx - min_gx) * kBaseGridPx;
        const float span_h = std::max(8.0f, max_gy - min_gy) * kBaseGridPx;
        const float fit_z = std::clamp(
            std::min((canvas_size.x - 80.0f) / span_w, (canvas_size.y - 80.0f) / span_h),
            0.42f, 1.25f);
        viewport.zoom = fit_z;
        const float grid_px = kBaseGridPx * viewport.zoom;
        const float mid_gx = 0.5f * (min_gx + max_gx);
        const float mid_gy = 0.5f * (min_gy + max_gy);
        viewport.pan.x = canvas_size.x * 0.5f - mid_gx * grid_px;
        viewport.pan.y = canvas_size.y * 0.5f - mid_gy * grid_px;
        viewport.needs_auto_fit = false;
    }

    const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
    const ImVec2 canvas_max(canvas_min.x + canvas_size.x, canvas_min.y + canvas_size.y);
    ImGui::InvisibleButton("##schematic_canvas", canvas_size,
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonMiddle |
                               ImGuiButtonFlags_MouseButtonRight);

    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // 1. Zoom & Pan
    if (hovered && io.MouseWheel != 0.0f) {
        const float old_z = viewport.zoom;
        const float factor = (io.MouseWheel > 0.0f) ? 1.12f : (1.0f / 1.12f);
        viewport.zoom = std::clamp(viewport.zoom * factor, 0.35f, 2.6f);
        const float sc = viewport.zoom / old_z;
        const float mx = mouse.x - canvas_min.x;
        const float my = mouse.y - canvas_min.y;
        viewport.pan.x = mx - (mx - viewport.pan.x) * sc;
        viewport.pan.y = my - (my - viewport.pan.y) * sc;
    }
    if ((hovered || ImGui::IsItemActive()) &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
         (ImGui::IsMouseDragging(ImGuiMouseButton_Right) && !viewport.has_wire_start))) {
        viewport.pan.x += io.MouseDelta.x;
        viewport.pan.y += io.MouseDelta.y;
    }

    const float grid_px = kBaseGridPx * viewport.zoom;
    const ImVec2 origin(canvas_min.x + viewport.pan.x, canvas_min.y + viewport.pan.y);

    // 2. Drag-and-drop from Left Component Catalog OR Templates Library
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kCatalogDragDropPayload)) {
            if (payload->DataSize == sizeof(int)) {
                notify_undo();
                const ImVec2 gpos = screen_to_grid(origin, mouse, grid_px);
                edit.dropped_catalog_index = *static_cast<const int*>(payload->Data);
                edit.dropped_gx = std::round(gpos.x);
                edit.dropped_gy = std::round(gpos.y);
                edit.project_mutated = true;
            }
        }
        if (const ImGuiPayload* tpayload = ImGui::AcceptDragDropPayload(kTemplateDragDropPayload)) {
            if (tpayload->DataSize == sizeof(int)) {
                notify_undo();
                const ImVec2 gpos = screen_to_grid(origin, mouse, grid_px);
                edit.dropped_template_index = *static_cast<const int*>(tpayload->Data);
                edit.dropped_gx = std::round(gpos.x);
                edit.dropped_gy = std::round(gpos.y);
                edit.project_mutated = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    // 3. Keyboard shortcuts: R = Rotate, Delete = Remove, Ctrl+A = Select All, Ctrl+C/V/D = Copy/Paste/Duplicate
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            viewport.has_wire_start = false;
            viewport.dragging = false;
            viewport.box_selecting = false;
            viewport.tool = SchematicTool::Select;
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
            viewport.selected_ids.clear();
            for (const auto& c : project.components) {
                viewport.selected_ids.insert(c.id);
                if (viewport.selected_component_id.empty()) viewport.selected_component_id = c.id;
            }
            edit.status_message = "Selected all (" + std::to_string(viewport.selected_ids.size()) + " parts)";
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C) && !viewport.selected_ids.empty()) {
            const std::size_t n = copy_selection_to_clipboard();
            edit.status_message = "Copied " + std::to_string(n) + " part(s)";
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V) && !viewport.clipboard.empty()) {
            const ImVec2 gpos = hovered ? screen_to_grid(origin, mouse, grid_px) : ImVec2(4.0f, 4.0f);
            const std::size_t n = paste_clipboard_at(std::round(gpos.x), std::round(gpos.y));
            edit.status_message = "Pasted " + std::to_string(n) + " part(s)";
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D) && !viewport.selected_ids.empty()) {
            if (copy_selection_to_clipboard() > 0) {
                float cx = 0.0f, cy = 0.0f;
                int cnt = 0;
                for (const auto& id : viewport.selected_ids) {
                    if (auto it = viewport.placements.find(id); it != viewport.placements.end()) {
                        cx += it->second.gx;
                        cy += it->second.gy;
                        ++cnt;
                    }
                }
                if (cnt > 0) { cx /= static_cast<float>(cnt); cy /= static_cast<float>(cnt); }
                const std::size_t n = paste_clipboard_at(std::round(cx) + 4.0f, std::round(cy) + 4.0f);
                edit.status_message = "Duplicated " + std::to_string(n) + " part(s)";
            }
        }
        if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_R) && !viewport.selected_ids.empty()) {
            const std::size_t n = rotate_selection();
            edit.status_message = "Rotated " + std::to_string(n) + " part(s)";
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) &&
            !viewport.selected_ids.empty()) {
            const std::size_t n = delete_selection();
            edit.status_message = "Deleted " + std::to_string(n) + " part(s)";
        }
    }

    // Collect screen positions of all pins
    struct PinScreen {
        std::size_t comp_idx = 0;
        std::size_t pin_idx = 0;
        std::string comp_id;
        std::string pin_name;
        std::string net_name;
        ImVec2 pos{};
    };
    std::vector<PinScreen> all_pins;
    std::unordered_map<std::string, std::vector<std::size_t>> net_pin_indices;

    for (std::size_t ci = 0; ci < project.components.size(); ++ci) {
        const auto& comp = project.components[ci];
        const auto& pl = viewport.placements[comp.id];
        const ImVec2 c_pos = grid_to_screen(origin, pl.gx, pl.gy, grid_px);
        for (std::size_t pi = 0; pi < comp.pins.size(); ++pi) {
            const ImVec2 local = component_pin_local_offset(comp, pi);
            const ImVec2 rot = rotate_local(local.x, local.y, pl.rotation);
            const ImVec2 p_pos(c_pos.x + rot.x * grid_px, c_pos.y + rot.y * grid_px);
            const std::size_t idx = all_pins.size();
            all_pins.push_back(PinScreen{
                .comp_idx = ci,
                .pin_idx = pi,
                .comp_id = comp.id,
                .pin_name = comp.pins[pi].pin_name,
                .net_name = comp.pins[pi].net_name,
                .pos = p_pos,
            });
            if (!comp.pins[pi].net_name.empty()) {
                net_pin_indices[comp.pins[pi].net_name].push_back(idx);
            }
        }
    }

    // 4. Hit-testing (pins first, then component bodies)
    int hovered_pin_idx = -1;
    std::string hovered_comp_id;
    std::string hovered_net;

    if (hovered) {
        float best_pin_d = 13.0f * std::max(0.75f, viewport.zoom);
        for (std::size_t i = 0; i < all_pins.size(); ++i) {
            const float d = std::hypot(mouse.x - all_pins[i].pos.x, mouse.y - all_pins[i].pos.y);
            if (d < best_pin_d) {
                best_pin_d = d;
                hovered_pin_idx = static_cast<int>(i);
                hovered_net = all_pins[i].net_name;
            }
        }

        if (hovered_pin_idx < 0) {
            for (const auto& comp : project.components) {
                const auto& pl = viewport.placements[comp.id];
                const ImVec2 cp = grid_to_screen(origin, pl.gx, pl.gy, grid_px);
                const float r = 1.65f * grid_px;
                if (std::fabs(mouse.x - cp.x) <= r && std::fabs(mouse.y - cp.y) <= r) {
                    hovered_comp_id = comp.id;
                    break;
                }
            }
        }

        // Right-click release (not a pan drag) opens contextual menu: Pin / Component / Empty Sheet!
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            const ImVec2 drag_delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right, 0.0f);
            if (std::hypot(drag_delta.x, drag_delta.y) < 5.0f) {
                viewport.has_wire_start = false;
                const ImVec2 gpos = screen_to_grid(origin, mouse, grid_px);
                viewport.ctx_click_grid = ImVec2(std::round(gpos.x), std::round(gpos.y));
                if (hovered_pin_idx >= 0) {
                    viewport.ctx_comp_id = all_pins[static_cast<std::size_t>(hovered_pin_idx)].comp_id;
                    viewport.ctx_pin_idx = all_pins[static_cast<std::size_t>(hovered_pin_idx)].pin_idx;
                    ImGui::OpenPopup("##SchematicPinCtx");
                } else if (!hovered_comp_id.empty()) {
                    if (!viewport.selected_ids.contains(hovered_comp_id)) {
                        viewport.selected_ids.clear();
                        viewport.selected_ids.insert(hovered_comp_id);
                    }
                    viewport.selected_component_id = hovered_comp_id;
                    viewport.ctx_comp_id = hovered_comp_id;
                    ImGui::OpenPopup("##SchematicCompCtx");
                } else {
                    ImGui::OpenPopup("##SchematicCanvasCtx");
                }
            }
        }

        // Left-click tool actions
        if (viewport.tool == SchematicTool::Probe) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                std::string target_net;
                if (hovered_pin_idx >= 0) {
                    target_net = all_pins[static_cast<std::size_t>(hovered_pin_idx)].net_name;
                } else if (!hovered_net.empty()) {
                    target_net = hovered_net;
                }
                if (!target_net.empty() && !is_gnd(target_net)) {
                    viewport.probed_net_name = target_net;
                    edit.probe_net_changed = true;
                    edit.status_message = "Probing net '" + target_net + "'";
                }
            }
        } else if (viewport.tool == SchematicTool::Wire) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (hovered_pin_idx >= 0) {
                    const auto& hp = all_pins[static_cast<std::size_t>(hovered_pin_idx)];
                    if (!viewport.has_wire_start) {
                        viewport.has_wire_start = true;
                        viewport.wire_start_comp_id = hp.comp_id;
                        viewport.wire_start_pin_idx = hp.pin_idx;
                    } else {
                        notify_undo();
                        std::string net_name;
                        if (connect_two_pins(
                                project,
                                viewport.wire_start_comp_id,
                                viewport.wire_start_pin_idx,
                                hp.comp_id,
                                hp.pin_idx,
                                net_name)) {
                            edit.project_mutated = true;
                            edit.status_message = "Connected to net '" + net_name + "'";
                        }
                        viewport.has_wire_start = false;
                    }
                } else {
                    viewport.has_wire_start = false;
                }
            }
        } else {
            // Select, Multi-Select (Shift+Click / Marquee Box), & Multi-Drag
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                const std::string clicked_id =
                    (hovered_pin_idx >= 0) ? all_pins[static_cast<std::size_t>(hovered_pin_idx)].comp_id
                                           : hovered_comp_id;
                if (!clicked_id.empty()) {
                    if (io.KeyShift) {
                        if (viewport.selected_ids.contains(clicked_id)) {
                            viewport.selected_ids.erase(clicked_id);
                            if (viewport.selected_component_id == clicked_id) {
                                viewport.selected_component_id =
                                    viewport.selected_ids.empty() ? "" : *viewport.selected_ids.begin();
                            }
                        } else {
                            viewport.selected_ids.insert(clicked_id);
                            viewport.selected_component_id = clicked_id;
                        }
                    } else {
                        if (!viewport.selected_ids.contains(clicked_id)) {
                            viewport.selected_ids.clear();
                            viewport.selected_ids.insert(clicked_id);
                        }
                        viewport.selected_component_id = clicked_id;
                    }
                    // Start multi-component drag
                    if (!viewport.selected_ids.empty()) {
                        viewport.dragging = true;
                        viewport.drag_undo_pushed = false;
                        viewport.drag_start_mouse = mouse;
                        viewport.drag_orig_positions.clear();
                        for (const auto& sid : viewport.selected_ids) {
                            if (auto it = viewport.placements.find(sid); it != viewport.placements.end()) {
                                viewport.drag_orig_positions[sid] = ImVec2(it->second.gx, it->second.gy);
                            }
                        }
                    }
                } else {
                    // Start marquee box-selection on empty canvas
                    if (!io.KeyShift) {
                        viewport.selected_ids.clear();
                        viewport.selected_component_id.clear();
                    }
                    viewport.box_selecting = true;
                    viewport.box_start_screen = mouse;
                }
            }
            if (viewport.dragging) {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const float dgx = std::round((mouse.x - viewport.drag_start_mouse.x) / grid_px);
                    const float dgy = std::round((mouse.y - viewport.drag_start_mouse.y) / grid_px);
                    if ((std::fabs(dgx) >= 0.5f || std::fabs(dgy) >= 0.5f) && !viewport.drag_undo_pushed) {
                        notify_undo();
                        viewport.drag_undo_pushed = true;
                    }
                    for (const auto& [sid, orig] : viewport.drag_orig_positions) {
                        if (auto it = viewport.placements.find(sid); it != viewport.placements.end()) {
                            it->second.gx = orig.x + dgx;
                            it->second.gy = orig.y + dgy;
                        }
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    viewport.dragging = false;
                    viewport.drag_undo_pushed = false;
                    viewport.drag_orig_positions.clear();
                }
            }
            if (viewport.box_selecting) {
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    const float x0 = std::min(viewport.box_start_screen.x, mouse.x);
                    const float x1 = std::max(viewport.box_start_screen.x, mouse.x);
                    const float y0 = std::min(viewport.box_start_screen.y, mouse.y);
                    const float y1 = std::max(viewport.box_start_screen.y, mouse.y);
                    if ((x1 - x0) > 6.0f || (y1 - y0) > 6.0f) {
                        for (const auto& comp : project.components) {
                            const auto& pl = viewport.placements[comp.id];
                            const ImVec2 cp = grid_to_screen(origin, pl.gx, pl.gy, grid_px);
                            if (cp.x >= x0 && cp.x <= x1 && cp.y >= y0 && cp.y <= y1) {
                                viewport.selected_ids.insert(comp.id);
                                if (viewport.selected_component_id.empty()) {
                                    viewport.selected_component_id = comp.id;
                                }
                            }
                        }
                        if (!viewport.selected_ids.empty()) {
                            edit.status_message = "Selected " + std::to_string(viewport.selected_ids.size()) + " part(s)";
                        }
                    }
                    viewport.box_selecting = false;
                }
            }
        }
    } else {
        if (viewport.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            viewport.dragging = false;
            viewport.drag_orig_positions.clear();
        }
        if (viewport.box_selecting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            viewport.box_selecting = false;
        }
    }

    // Pin right-click context menu
    if (ImGui::BeginPopup("##SchematicPinCtx")) {
        auto assign_pin_net = [&](const std::string& net_val, const char* desc) {
            notify_undo();
            for (auto& c : project.components) {
                if (c.id == viewport.ctx_comp_id && viewport.ctx_pin_idx < c.pins.size()) {
                    c.pins[viewport.ctx_pin_idx].net_name = net_val;
                    layout::rebuild_psim_nets(project);
                    edit.project_mutated = true;
                    edit.status_message = std::string("Pin tied to ") + desc;
                    break;
                }
            }
        };
        ImGui::TextDisabled("%s pin", viewport.ctx_comp_id.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("Connect to GND (0)")) assign_pin_net("0", "GND");
        if (ImGui::MenuItem("Connect to VCC (+V)")) assign_pin_net("vcc", "VCC");
        if (ImGui::MenuItem("Connect to IN")) assign_pin_net("in", "IN");
        if (ImGui::MenuItem("Connect to OUT")) assign_pin_net("out", "OUT");
        ImGui::Separator();
        if (ImGui::MenuItem("Disconnect Pin")) assign_pin_net("", "(floating)");
        ImGui::EndPopup();
    }

    // Component / Selection right-click context menu (Quick Swap Value/Model, Replace with Template, Copy/Dup/Rotate/Delete)
    if (ImGui::BeginPopup("##SchematicCompCtx")) {
        layout::PsimComponent* primary = nullptr;
        for (auto& c : project.components) {
            if (c.id == viewport.ctx_comp_id) {
                primary = &c;
                break;
            }
        }
        if (viewport.selected_ids.size() > 1) {
            ImGui::TextDisabled("Selection (%zu parts)", viewport.selected_ids.size());
        } else if (primary != nullptr) {
            ImGui::TextDisabled("%s (%s %s)", primary->id.c_str(), primary->type.c_str(),
                                format_value_label(primary->type, primary->value).c_str());
        }
        ImGui::Separator();

        // Quick Change Value / Model submenu
        if (primary != nullptr && viewport.selected_ids.size() == 1) {
            auto apply_quick_val = [&](const char* val, bool is_model) {
                notify_undo();
                primary->value = val;
                if (is_model) primary->model = val;
                primary->footprint = layout::infer_default_footprint(primary->type, val);
                edit.project_mutated = true;
                edit.status_message = primary->id + " -> " + format_value_label(primary->type, val);
            };
            if (ImGui::BeginMenu("Change Value / Model")) {
                if (primary->type == "R") {
                    for (const char* v : {"100", "470", "1k", "2.2k", "4.7k", "10k", "22k", "47k", "100k", "470k", "1M"}) {
                        if (ImGui::MenuItem(v, nullptr, primary->value == v)) apply_quick_val(v, false);
                    }
                } else if (primary->type == "C") {
                    for (const char* v : {"100pF", "220pF", "470pF", "1nF", "4.7nF", "10nF", "22nF", "47nF", "100nF", "1uF", "10uF", "22uF", "100uF"}) {
                        if (ImGui::MenuItem(v, nullptr, primary->value == v)) apply_quick_val(v, false);
                    }
                } else if (primary->type == "Pot") {
                    for (const char* v : {"10k", "25k", "50k", "100k", "250k", "500k", "1M"}) {
                        if (ImGui::MenuItem(v, nullptr, primary->value == v)) apply_quick_val(v, false);
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Taper: Linear", nullptr, primary->pot_taper == "linear")) {
                        notify_undo();
                        primary->pot_taper = "linear";
                        edit.project_mutated = true;
                    }
                    if (ImGui::MenuItem("Taper: Logarithmic (Audio)", nullptr, primary->pot_taper == "log")) {
                        notify_undo();
                        primary->pot_taper = "log";
                        edit.project_mutated = true;
                    }
                } else if (primary->type == "Diode") {
                    for (const char* m : {"1N4148", "1N34A", "LED", "1N4001"}) {
                        if (ImGui::MenuItem(m, nullptr, primary->model == m || primary->value == m)) apply_quick_val(m, true);
                    }
                } else if (primary->type == "OpAmp" || primary->type == "IC") {
                    for (const char* m : {"TL072", "JRC4558", "NE5532", "LM741", "LM308", "LM386"}) {
                        if (ImGui::MenuItem(m, nullptr, primary->model == m || primary->value == m)) apply_quick_val(m, true);
                    }
                } else if (primary->type == "BJT") {
                    for (const char* m : {"2N3904", "2N5088", "BC547"}) {
                        if (ImGui::MenuItem(m, nullptr, primary->model == m || primary->value == m)) apply_quick_val(m, true);
                    }
                } else if (primary->type == "JFET") {
                    for (const char* m : {"J201", "2N5457"}) {
                        if (ImGui::MenuItem(m, nullptr, primary->model == m || primary->value == m)) apply_quick_val(m, true);
                    }
                } else if (primary->type == "Triode") {
                    for (const char* m : {"12AX7", "12AU7", "12AT7", "6N2P"}) {
                        if (ImGui::MenuItem(m, nullptr, primary->model == m || primary->value == m)) apply_quick_val(m, true);
                    }
                }
                ImGui::EndMenu();
            }
        }

        // Replace Selected Component or Block with any Template (preserving IN/OUT wiring!)
        if (ImGui::BeginMenu("Replace with Template")) {
            const auto& tpls = circuit_templates();
            for (std::size_t ti = 0; ti < tpls.size(); ++ti) {
                if (ImGui::MenuItem(tpls[ti].name, tpls[ti].category)) {
                    replace_selection_with_template(static_cast<int>(ti));
                }
            }
            ImGui::EndMenu();
        }

        ImGui::Separator();
        if (ImGui::MenuItem("Rotate 90\xC2\xB0", "R")) {
            const std::size_t n = rotate_selection();
            edit.status_message = "Rotated " + std::to_string(n) + " part(s)";
        }
        if (ImGui::MenuItem("Copy", "Ctrl+C")) {
            const std::size_t n = copy_selection_to_clipboard();
            edit.status_message = "Copied " + std::to_string(n) + " part(s)";
        }
        if (ImGui::MenuItem("Duplicate", "Ctrl+D")) {
            if (copy_selection_to_clipboard() > 0) {
                const std::size_t n = paste_clipboard_at(viewport.ctx_click_grid.x + 4.0f, viewport.ctx_click_grid.y + 4.0f);
                edit.status_message = "Duplicated " + std::to_string(n) + " part(s)";
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Delete", "Del")) {
            const std::size_t n = delete_selection();
            edit.status_message = "Deleted " + std::to_string(n) + " part(s)";
        }
        ImGui::EndPopup();
    }

    // Empty Canvas right-click context menu (Paste, Insert Template Here, Add Part Here, Select All)
    if (ImGui::BeginPopup("##SchematicCanvasCtx")) {
        if (ImGui::MenuItem("Paste Here", "Ctrl+V", false, !viewport.clipboard.empty())) {
            const std::size_t n = paste_clipboard_at(viewport.ctx_click_grid.x, viewport.ctx_click_grid.y);
            edit.status_message = "Pasted " + std::to_string(n) + " part(s)";
        }
        if (ImGui::BeginMenu("Insert Template Here")) {
            const auto& tpls = circuit_templates();
            for (std::size_t ti = 0; ti < tpls.size(); ++ti) {
                if (ImGui::MenuItem(tpls[ti].name, tpls[ti].category)) {
                    notify_undo();
                    edit.status_message = stamp_template_into_project(
                        static_cast<int>(ti), project, viewport,
                        viewport.ctx_click_grid.x, viewport.ctx_click_grid.y);
                    edit.project_mutated = true;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Add Part Here")) {
            const auto& catalog = component_catalog();
            for (std::size_t ci = 0; ci < catalog.size(); ++ci) {
                if (std::string_view(catalog[ci].type) == "Terminal") continue;
                if (ImGui::MenuItem(catalog[ci].display_name, catalog[ci].default_value)) {
                    notify_undo();
                    edit.dropped_catalog_index = static_cast<int>(ci);
                    edit.dropped_gx = viewport.ctx_click_grid.x;
                    edit.dropped_gy = viewport.ctx_click_grid.y;
                    edit.project_mutated = true;
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Select All", "Ctrl+A")) {
            viewport.selected_ids.clear();
            for (const auto& c : project.components) {
                viewport.selected_ids.insert(c.id);
                if (viewport.selected_component_id.empty()) viewport.selected_component_id = c.id;
            }
        }
        if (ImGui::MenuItem("Auto-Arrange Schematic")) {
            notify_undo();
            auto_arrange_schematic(project, viewport);
            edit.status_message = "Auto-arranged schematic";
        }
        ImGui::EndPopup();
    }

    // 5. Render Background (Graph Paper or Dark CAD Blueprint)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(canvas_min, canvas_max, true);

    const bool paper = viewport.paper_mode;
    const ImU32 bg_col = paper ? IM_COL32(246, 244, 237, 255) : IM_COL32(14, 16, 22, 255);
    const ImU32 grid_minor = paper ? IM_COL32(220, 224, 232, 200) : IM_COL32(30, 34, 46, 175);
    const ImU32 grid_major = paper ? IM_COL32(194, 202, 218, 220) : IM_COL32(46, 52, 70, 205);
    const ImU32 ink_col = paper ? IM_COL32(24, 28, 38, 255) : IM_COL32(232, 236, 245, 255);
    const ImU32 wire_col = paper ? IM_COL32(22, 118, 72, 235) : IM_COL32(74, 222, 128, 215);
    const ImU32 wire_hi = paper ? IM_COL32(79, 70, 229, 255) : IM_COL32(99, 210, 255, 255);
    const ImU32 accent_col = paper ? IM_COL32(79, 70, 229, 255) : IM_COL32(129, 140, 248, 255);
    const ImU32 vcc_col = paper ? IM_COL32(205, 36, 36, 255) : IM_COL32(248, 113, 113, 255);
    const ImU32 lbl_id_col = paper ? IM_COL32(20, 24, 34, 255) : IM_COL32(240, 242, 248, 255);
    const ImU32 lbl_val_col = paper ? IM_COL32(68, 78, 102, 255) : IM_COL32(158, 168, 194, 255);

    dl->AddRectFilled(canvas_min, canvas_max, bg_col);

    if (grid_px >= 9.0f) {
        const int gx0 = static_cast<int>(std::floor((canvas_min.x - origin.x) / grid_px));
        const int gx1 = static_cast<int>(std::ceil((canvas_max.x - origin.x) / grid_px));
        const int gy0 = static_cast<int>(std::floor((canvas_min.y - origin.y) / grid_px));
        const int gy1 = static_cast<int>(std::ceil((canvas_max.y - origin.y) / grid_px));
        for (int gx = gx0; gx <= gx1; ++gx) {
            const float x = origin.x + static_cast<float>(gx) * grid_px;
            const bool maj = (gx % 5 == 0);
            dl->AddLine(ImVec2(x, canvas_min.y), ImVec2(x, canvas_max.y), maj ? grid_major : grid_minor, maj ? 1.1f : 0.75f);
        }
        for (int gy = gy0; gy <= gy1; ++gy) {
            const float y = origin.y + static_cast<float>(gy) * grid_px;
            const bool maj = (gy % 5 == 0);
            dl->AddLine(ImVec2(canvas_min.x, y), ImVec2(canvas_max.x, y), maj ? grid_major : grid_minor, maj ? 1.1f : 0.75f);
        }
    }

    // Sheet title block in bottom-right corner (engineering drawing style!)
    {
        char title_buf[192];
        std::snprintf(title_buf, sizeof(title_buf), "%s  |  +%.0fV  |  %zu parts",
                      project.meta.name.empty() ? "Untitled Schematic" : project.meta.name.c_str(),
                      project.meta.supply_voltage,
                      project.components.size());
        const ImVec2 ts = ImGui::CalcTextSize(title_buf);
        const ImVec2 tb0(canvas_max.x - ts.x - 24.0f, canvas_max.y - ts.y - 16.0f);
        const ImVec2 tb1(canvas_max.x - 10.0f, canvas_max.y - 8.0f);
        dl->AddRectFilled(tb0, tb1, paper ? IM_COL32(255, 255, 252, 225) : IM_COL32(22, 24, 34, 225), 5.0f);
        dl->AddRect(tb0, tb1, grid_major, 5.0f, 0, 1.0f);
        dl->AddText(ImVec2(tb0.x + 7.0f, tb0.y + 4.0f), lbl_id_col, title_buf);
    }

    // Helper for Voltage Heatmap coloring (Blue = 0V, Cyan/Green = mid, Amber/Red = hot/clipping)
    auto heatmap_color = [&](const std::string& net_name) -> ImU32 {
        if (!viewport.heatmap_enabled || telemetry == nullptr || !telemetry->valid) {
            return wire_col;
        }
        const auto it = telemetry->nets.find(net_name);
        if (it == telemetry->nets.end()) return wire_col;
        const float heat = std::clamp(
            std::max(it->second.vpp * 0.45f, std::fabs(it->second.dc_bias_v) / std::max(4.5f, static_cast<float>(project.meta.supply_voltage))),
            0.0f, 1.0f);
        if (it->second.clipping) return IM_COL32(239, 68, 68, 255);
        if (heat < 0.35f) {
            const float t = heat / 0.35f;
            return IM_COL32(static_cast<int>(56 + t * 0), static_cast<int>(140 + t * 70), static_cast<int>(248 - t * 60), 255);
        }
        if (heat < 0.70f) {
            const float t = (heat - 0.35f) / 0.35f;
            return IM_COL32(static_cast<int>(56 + t * 190), static_cast<int>(210 - t * 50), static_cast<int>(188 - t * 170), 255);
        }
        const float t = (heat - 0.70f) / 0.30f;
        return IM_COL32(245, static_cast<int>(160 - t * 100), static_cast<int>(18 + t * 30), 255);
    };

    // 6. Orthogonal Manhattan Wire Routing for every Signal Net
    for (const auto& [net_name, pin_list] : net_pin_indices) {
        if (is_power_or_gnd(net_name) || pin_list.size() < 2) continue;

        const bool is_probed = (!viewport.probed_net_name.empty() && viewport.probed_net_name == net_name);
        const bool hi = (!hovered_net.empty() && hovered_net == net_name) || is_probed;
        const ImU32 base_wire = heatmap_color(net_name);
        const ImU32 col = is_probed ? IM_COL32(34, 211, 238, 255) : (hi ? wire_hi : base_wire);
        const float w_thick = hi ? std::max(2.8f, 3.2f * viewport.zoom)
                                 : (viewport.heatmap_enabled ? std::max(2.2f, 2.5f * viewport.zoom) : std::max(1.5f, 2.0f * viewport.zoom));

        // Sort pins left-to-right for clean chain/trunk routing
        std::vector<ImVec2> pts;
        pts.reserve(pin_list.size());
        for (std::size_t pidx : pin_list) pts.push_back(all_pins[pidx].pos);
        std::sort(pts.begin(), pts.end(), [](ImVec2 a, ImVec2 b) {
            return (std::fabs(a.x - b.x) > 1.0f) ? (a.x < b.x) : (a.y < b.y);
        });

        // Hover check on wire segments
        if (pts.size() == 2) {
            const ImVec2 a = pts[0];
            const ImVec2 b = pts[1];
            const float mid_x = 0.5f * (a.x + b.x);
            const ImVec2 p1(mid_x, a.y);
            const ImVec2 p2(mid_x, b.y);
            if (hovered && hovered_net.empty() &&
                (seg_dist(mouse, a, p1) < 7.0f || seg_dist(mouse, p1, p2) < 7.0f || seg_dist(mouse, p2, b) < 7.0f)) {
                hovered_net = net_name;
            }
            dl->AddLine(a, p1, col, w_thick);
            dl->AddLine(p1, p2, col, w_thick);
            dl->AddLine(p2, b, col, w_thick);
        } else {
            // Horizontal trunk at median Y with clean vertical drop branches + junction dots
            std::vector<float> ys;
            ys.reserve(pts.size());
            float min_x = pts.front().x;
            float max_x = pts.back().x;
            for (const auto& p : pts) ys.push_back(p.y);
            std::sort(ys.begin(), ys.end());
            const float trunk_y = ys[ys.size() / 2];

            if (hovered && hovered_net.empty() &&
                seg_dist(mouse, ImVec2(min_x, trunk_y), ImVec2(max_x, trunk_y)) < 7.0f) {
                hovered_net = net_name;
            }
            dl->AddLine(ImVec2(min_x, trunk_y), ImVec2(max_x, trunk_y), col, w_thick);
            for (const auto& p : pts) {
                const ImVec2 jpt(p.x, trunk_y);
                if (hovered && hovered_net.empty() && seg_dist(mouse, p, jpt) < 7.0f) {
                    hovered_net = net_name;
                }
                dl->AddLine(p, jpt, col, w_thick);
                if (p.x > min_x + 2.0f && p.x < max_x - 2.0f) {
                    dl->AddCircleFilled(jpt, 3.3f * std::max(0.75f, viewport.zoom), col, 12);
                }
            }
        }
    }

    // Live rubber-band wire preview while drawing
    if (viewport.tool == SchematicTool::Wire && viewport.has_wire_start) {
        ImVec2 start_pos = mouse;
        for (const auto& ps : all_pins) {
            if (ps.comp_id == viewport.wire_start_comp_id && ps.pin_idx == viewport.wire_start_pin_idx) {
                start_pos = ps.pos;
                break;
            }
        }
        const ImVec2 end_pos = (hovered_pin_idx >= 0) ? all_pins[static_cast<std::size_t>(hovered_pin_idx)].pos : mouse;
        const ImVec2 knee(end_pos.x, start_pos.y);
        dl->AddLine(start_pos, knee, accent_col, 2.4f);
        dl->AddLine(knee, end_pos, accent_col, 2.4f);
        dl->AddCircleFilled(start_pos, 4.5f, accent_col, 12);
        dl->AddCircleFilled(end_pos, 4.5f, colors::kLedGreen, 12);
    }

    // 7. Draw Components + Non-Overlapping Labels
    std::vector<ImVec4> placed_labels;
    auto overlaps_any = [&](const ImVec4& r) -> bool {
        for (const auto& o : placed_labels) {
            if (!(r.z + 3.0f < o.x || r.x - 3.0f > o.z || r.w + 2.0f < o.y || r.y - 2.0f > o.w)) {
                return true;
            }
        }
        return false;
    };

    for (const auto& comp : project.components) {
        const auto& pl = viewport.placements[comp.id];
        const ImVec2 cp = grid_to_screen(origin, pl.gx, pl.gy, grid_px);
        const bool is_sel = viewport.selected_ids.contains(comp.id) || (comp.id == viewport.selected_component_id);

        if (is_sel) {
            const float pad = 1.85f * grid_px;
            dl->AddRectFilled(
                ImVec2(cp.x - pad, cp.y - pad),
                ImVec2(cp.x + pad, cp.y + pad),
                paper ? IM_COL32(79, 70, 229, 28) : IM_COL32(99, 102, 241, 40),
                8.0f);
            dl->AddRect(
                ImVec2(cp.x - pad, cp.y - pad),
                ImVec2(cp.x + pad, cp.y + pad),
                accent_col,
                8.0f,
                0,
                1.8f);
        }

        draw_schematic_symbol(dl, comp, cp, pl.rotation, grid_px, viewport.zoom, ink_col, accent_col, paper);

        // Component designator + value text (collision-avoided outside symbol body)
        const std::string val_str = format_value_label(comp.type, comp.value);
        const std::string line1 = comp.id + (comp.label.empty() || comp.label == comp.id ? "" : (" (" + comp.label + ")"));
        const ImVec2 s1 = ImGui::CalcTextSize(line1.c_str());
        const ImVec2 s2 = ImGui::CalcTextSize(val_str.c_str());
        const float box_w = std::max(s1.x, s2.x);
        const float box_h = s1.y + s2.y + 1.0f;

        const bool is_vert = ((pl.rotation % 180) != 0);
        const ImVec2 candidates[] = {
            is_vert ? ImVec2(cp.x + 1.05f * grid_px, cp.y - box_h * 0.5f)
                    : ImVec2(cp.x - box_w * 0.5f, cp.y - 1.15f * grid_px - box_h),
            is_vert ? ImVec2(cp.x - 1.05f * grid_px - box_w, cp.y - box_h * 0.5f)
                    : ImVec2(cp.x - box_w * 0.5f, cp.y + 1.05f * grid_px),
            ImVec2(cp.x - box_w * 0.5f, cp.y - 1.85f * grid_px - box_h),
            ImVec2(cp.x - box_w * 0.5f, cp.y + 1.75f * grid_px),
            ImVec2(cp.x + 1.65f * grid_px, cp.y - box_h * 0.5f),
        };
        ImVec2 chosen = candidates[0];
        for (const auto& cand : candidates) {
            const ImVec4 rc(cand.x, cand.y, cand.x + box_w, cand.y + box_h);
            if (!overlaps_any(rc)) {
                chosen = cand;
                break;
            }
        }
        placed_labels.push_back(ImVec4(chosen.x, chosen.y, chosen.x + box_w, chosen.y + box_h));

        dl->AddText(chosen, lbl_id_col, line1.c_str());
        dl->AddText(ImVec2(chosen.x, chosen.y + s1.y + 1.0f), lbl_val_col, val_str.c_str());
    }

    // 8. Draw Pin Terminals, GND/VCC/IN/OUT Flags
    bool drew_in_flag = false;
    bool drew_out_flag = false;
    for (std::size_t i = 0; i < all_pins.size(); ++i) {
        const auto& ps = all_pins[i];
        const bool is_hov = (static_cast<int>(i) == hovered_pin_idx);
        const bool is_net_hi = (!hovered_net.empty() && ps.net_name == hovered_net);
        const bool is_wire_src =
            viewport.has_wire_start &&
            ps.comp_id == viewport.wire_start_comp_id &&
            ps.pin_idx == viewport.wire_start_pin_idx;

        if (is_gnd(ps.net_name)) {
            draw_gnd_symbol(dl, ps.pos, std::max(0.75f, viewport.zoom), ink_col);
        } else if (is_vcc(ps.net_name)) {
            draw_vcc_symbol(dl, ps.pos, std::max(0.75f, viewport.zoom), vcc_col, project.meta.supply_voltage);
        } else if (is_in(ps.net_name) && !drew_in_flag) {
            draw_port_flag(dl, ps.pos, std::max(0.75f, viewport.zoom), true, paper);
            drew_in_flag = true;
        } else if (is_out(ps.net_name) && !drew_out_flag) {
            draw_port_flag(dl, ps.pos, std::max(0.75f, viewport.zoom), false, paper);
            drew_out_flag = true;
        }

        const float pin_r = (is_hov || is_wire_src) ? (5.2f * std::max(0.8f, viewport.zoom))
                                                    : (3.0f * std::max(0.75f, viewport.zoom));
        const ImU32 pcol = is_wire_src ? colors::kLedGreen
                                       : ((is_hov || is_net_hi) ? wire_hi
                                                                : (ps.net_name.empty() ? IM_COL32(239, 68, 68, 220) : wire_col));
        dl->AddCircleFilled(ps.pos, pin_r, pcol, 12);
        if (is_hov || viewport.tool == SchematicTool::Wire) {
            dl->AddCircle(ps.pos, pin_r + 2.0f, accent_col, 12, 1.4f);
        }
    }

    // Draw Marquee Box-Selection rectangle if active
    if (viewport.box_selecting) {
        const ImVec2 b0(std::min(viewport.box_start_screen.x, mouse.x), std::min(viewport.box_start_screen.y, mouse.y));
        const ImVec2 b1(std::max(viewport.box_start_screen.x, mouse.x), std::max(viewport.box_start_screen.y, mouse.y));
        dl->AddRectFilled(b0, b1, paper ? IM_COL32(79, 70, 229, 36) : IM_COL32(99, 102, 241, 46), 3.0f);
        dl->AddRect(b0, b1, accent_col, 3.0f, 0, 1.5f);
    }

    // 8b. Live Virtual Probe Floating Oscilloscope Card (when Probe tool active or net probed)
    if (telemetry != nullptr && telemetry->valid &&
        (viewport.tool == SchematicTool::Probe || !viewport.probed_net_name.empty())) {
        const std::string active_net =
            (!hovered_net.empty() && viewport.tool == SchematicTool::Probe)
                ? hovered_net
                : (hovered_pin_idx >= 0 && viewport.tool == SchematicTool::Probe &&
                           !all_pins[static_cast<std::size_t>(hovered_pin_idx)].net_name.empty()
                       ? all_pins[static_cast<std::size_t>(hovered_pin_idx)].net_name
                       : viewport.probed_net_name);
        if (!active_net.empty()) {
            const float cw = 232.0f;
            const float ch = 104.0f;
            const ImVec2 c0(canvas_min.x + 12.0f, canvas_max.y - ch - 12.0f);
            const ImVec2 c1(c0.x + cw, c0.y + ch);
            dl->AddRectFilled(c0, c1, IM_COL32(15, 18, 28, 240), 7.0f);
            dl->AddRect(c0, c1, IM_COL32(34, 211, 238, 220), 7.0f, 0, 1.5f);

            char hdr[96]{};
            if (auto it = telemetry->nets.find(active_net); it != telemetry->nets.end()) {
                std::snprintf(hdr, sizeof(hdr), "PROBE [%s] DC:%+.2fV Vpp:%.2fV%s",
                              active_net.c_str(), it->second.dc_bias_v, it->second.vpp,
                              it->second.clipping ? " CLIP" : "");
            } else {
                std::snprintf(hdr, sizeof(hdr), "PROBE [%s] (click wire/pin)", active_net.c_str());
            }
            dl->AddText(ImVec2(c0.x + 8.0f, c0.y + 6.0f), IM_COL32(34, 211, 238, 255), hdr);

            // Mini oscilloscope waveform trace
            const float gx0 = c0.x + 8.0f;
            const float gx1 = c1.x - 8.0f;
            const float gy0 = c0.y + 26.0f;
            const float gy1 = c1.y - 8.0f;
            const float gmid = 0.5f * (gy0 + gy1);
            dl->AddRectFilled(ImVec2(gx0, gy0), ImVec2(gx1, gy1), IM_COL32(9, 11, 18, 255), 4.0f);
            dl->AddLine(ImVec2(gx0, gmid), ImVec2(gx1, gmid), IM_COL32(50, 56, 74, 180), 1.0f);

            float max_abs = 0.5f;
            for (float s : telemetry->waveform) max_abs = std::max(max_abs, std::fabs(s));
            std::array<ImVec2, 128> wpts{};
            for (std::size_t i = 0; i < wpts.size(); ++i) {
                const float s = telemetry->waveform[i * 2];
                const float nx = static_cast<float>(i) / static_cast<float>(wpts.size() - 1);
                const float ny = std::clamp(s / max_abs, -1.0f, 1.0f);
                wpts[i] = ImVec2(gx0 + nx * (gx1 - gx0), gmid - ny * ((gy1 - gy0) * 0.44f));
            }
            dl->AddPolyline(wpts.data(), static_cast<int>(wpts.size()), IM_COL32(52, 211, 153, 255), ImDrawFlags_None, 1.7f);
        }
    }

    dl->PopClipRect();

    // 9. Tooltip for hovered pin or net (includes live DC bias / Vpp when telemetry is active!)
    if (hovered_pin_idx >= 0) {
        const auto& hp = all_pins[static_cast<std::size_t>(hovered_pin_idx)];
        ImGui::BeginTooltip();
        ImGui::Text("%s.%s", hp.comp_id.c_str(), hp.pin_name.c_str());
        ImGui::TextColored(ImVec4(0.45f, 0.72f, 1.0f, 1.0f),
                           "Net: %s", hp.net_name.empty() ? "(unconnected)" : hp.net_name.c_str());
        if (telemetry != nullptr && telemetry->valid) {
            if (auto it = telemetry->nets.find(hp.net_name); it != telemetry->nets.end()) {
                ImGui::TextColored(
                    it->second.clipping ? ImVec4(0.95f, 0.30f, 0.30f, 1.0f) : ImVec4(0.20f, 0.85f, 0.55f, 1.0f),
                    "DC Bias: %+.2f V | Vpp: %.2f V%s",
                    it->second.dc_bias_v, it->second.vpp, it->second.clipping ? " [CLIP]" : "");
            }
        }
        ImGui::TextDisabled("Right-click pin: GND / VCC / IN / OUT | Probe tool: click to lock scope");
        ImGui::EndTooltip();
    } else if (!hovered_net.empty() && !is_power_or_gnd(hovered_net)) {
        ImGui::BeginTooltip();
        ImGui::Text("Net: %s", hovered_net.c_str());
        if (telemetry != nullptr && telemetry->valid) {
            if (auto it = telemetry->nets.find(hovered_net); it != telemetry->nets.end()) {
                ImGui::TextColored(
                    it->second.clipping ? ImVec4(0.95f, 0.30f, 0.30f, 1.0f) : ImVec4(0.20f, 0.85f, 0.55f, 1.0f),
                    "DC Bias: %+.2f V | Vpp: %.2f V%s",
                    it->second.dc_bias_v, it->second.vpp, it->second.clipping ? " [CLIP]" : "");
            }
        }
        if (auto it = net_pin_indices.find(hovered_net); it != net_pin_indices.end()) {
            std::string list;
            for (std::size_t pidx : it->second) {
                if (!list.empty()) list += ", ";
                list += all_pins[pidx].comp_id + "." + all_pins[pidx].pin_name;
            }
            ImGui::TextDisabled("Connected: %s", list.c_str());
        }
        ImGui::EndTooltip();
    }

    return edit;
}

} // namespace tonegrid::ui
