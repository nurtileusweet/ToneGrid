#include "component_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

namespace {

ImU32 eia_digit_color(int digit) noexcept {
    switch (digit) {
    case 0: return IM_COL32(28, 28, 32, 255);    // Black
    case 1: return IM_COL32(139, 76, 38, 255);   // Brown
    case 2: return IM_COL32(220, 46, 46, 255);   // Red
    case 3: return IM_COL32(238, 128, 32, 255);  // Orange
    case 4: return IM_COL32(242, 212, 42, 255);  // Yellow
    case 5: return IM_COL32(46, 178, 86, 255);   // Green
    case 6: return IM_COL32(52, 118, 232, 255);  // Blue
    case 7: return IM_COL32(156, 74, 214, 255);  // Violet
    case 8: return IM_COL32(138, 144, 156, 255); // Grey
    case 9: return IM_COL32(242, 244, 248, 255); // White
    default: return IM_COL32(212, 175, 55, 255); // Gold
    }
}

std::string format_compact_num(double v) {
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

} // namespace

const std::vector<CatalogPart>& component_catalog() {
    static const std::vector<CatalogPart> kCatalog = {
        // Passives
        {"res_10k", "Resistor", "10k Axial 1/4W", "R", "10k", "AXIAL", "R", PartCategory::Passives},
        {"cap_cer", "Ceramic Cap", "100pF - 1nF", "C", "1nF", "CERAMIC", "C", PartCategory::Passives},
        {"cap_film", "Film Cap", "47nF Box Film", "C", "47nF", "FILM", "C", PartCategory::Passives},
        {"cap_elec", "Electrolytic", "10uF Polarized", "C", "10uF", "ELECTROLYTIC", "C", PartCategory::Passives},

        // Semiconductors
        {"diode_si", "1N4148 Diode", "Silicon Clipper", "Diode", "1N4148", "DO-35", "D", PartCategory::Semiconductors},
        {"diode_led", "Red LED", "High-Headroom Clip", "Diode", "LED", "LED-5MM", "D", PartCategory::Semiconductors},
        {"diode_ge", "1N34A Germanium", "Soft Vintage Clip", "Diode", "1N34A", "DO-7", "D", PartCategory::Semiconductors},
        {"bjt_npn", "2N5088 NPN", "High-Gain BJT", "BJT", "2N5088", "TO-92", "Q", PartCategory::Semiconductors},
        {"jfet_n", "J201 JFET", "Tube-Like N-JFET", "JFET", "J201", "TO-92", "Q", PartCategory::Semiconductors},
        {"tube_12ax7", "12AX7 Triode", "High-Gain Tube", "Triode", "12AX7", "NOVAL-9", "V", PartCategory::Semiconductors},
        {"tube_12au7", "12AU7 Triode", "12V/Warm Tube", "Triode", "12AU7", "NOVAL-9", "V", PartCategory::Semiconductors},

        // ICs (DIP-8)
        {"ic_tl072", "TL072", "DIP-8 Dual Op-Amp", "OpAmp", "TL072", "DIP-8", "U", PartCategory::ICs},
        {"ic_4558", "JRC4558", "DIP-8 TS808 Dual", "OpAmp", "JRC4558", "DIP-8", "U", PartCategory::ICs},
        {"ic_5532", "NE5532", "DIP-8 Low-Noise", "OpAmp", "NE5532", "DIP-8", "U", PartCategory::ICs},
        {"ic_lm308", "LM308", "DIP-8 Rat Op-Amp", "OpAmp", "LM308", "DIP-8", "U", PartCategory::ICs},
        {"ic_lm741", "LM741", "DIP-8 Classic Op-Amp", "OpAmp", "LM741", "DIP-8", "U", PartCategory::ICs},
        {"ic_lm386", "LM386", "DIP-8 Power Amp", "OpAmp", "LM386", "DIP-8", "U", PartCategory::ICs},

        // Pots & Jacks
        {"pot_lin", "Linear Pot", "B100k Rotary", "Pot", "100k", "POT-3", "VR", PartCategory::PotsAndJacks},
        {"pot_log", "Audio Log Pot", "A100k Rotary", "Pot", "100k", "POT-3", "VR", PartCategory::PotsAndJacks},
        {"jack_in", "Input Jack", "Guitar IN", "Terminal", "in", "JACK", "IN", PartCategory::PotsAndJacks},
        {"jack_out", "Output Jack", "Pedal OUT", "Terminal", "out", "JACK", "OUT", PartCategory::PotsAndJacks},
        {"pwr_vcc", "+9V Supply", "DC +9V Rail", "Terminal", "vcc", "RAIL", "VCC", PartCategory::PotsAndJacks},
        {"pwr_gnd", "Ground (0)", "0V Reference", "Terminal", "0", "RAIL", "GND", PartCategory::PotsAndJacks},
    };
    return kCatalog;
}

std::string format_engineering_value(std::string_view type, double val) {
    return layout::format_engineering_pretty(type, val);
}

std::string format_value_label(std::string_view type, std::string_view raw_value) {
    return layout::format_value_pretty(type, raw_value);
}

std::array<ImU32, 4> resistor_color_bands(double ohms) noexcept {
    // Default gold tolerance band (5%)
    const ImU32 gold = IM_COL32(214, 174, 58, 255);
    const ImU32 silver = IM_COL32(190, 196, 206, 255);

    if (!(ohms > 0.0) || !std::isfinite(ohms)) {
        return {eia_digit_color(1), eia_digit_color(0), eia_digit_color(2), gold};
    }

    int exp10 = static_cast<int>(std::floor(std::log10(ohms))) - 1;
    double scaled = ohms / std::pow(10.0, static_cast<double>(exp10));
    int sig = static_cast<int>(std::llround(scaled));
    if (sig >= 100) {
        sig /= 10;
        ++exp10;
    } else if (sig < 10) {
        sig *= 10;
        --exp10;
    }

    const int d1 = std::clamp(sig / 10, 0, 9);
    const int d2 = std::clamp(sig % 10, 0, 9);
    ImU32 mult_col = gold;
    if (exp10 >= 0 && exp10 <= 9) {
        mult_col = eia_digit_color(exp10);
    } else if (exp10 == -1) {
        mult_col = gold;
    } else if (exp10 <= -2) {
        mult_col = silver;
    }
    return {eia_digit_color(d1), eia_digit_color(d2), mult_col, gold};
}

std::string infer_footprint(std::string_view type, std::string_view raw_value) {
    return layout::infer_default_footprint(type, raw_value);
}

void draw_component_thumbnail(
    ImDrawList* dl,
    ImVec2 p_min,
    ImVec2 p_max,
    std::string_view type,
    std::string_view footprint,
    std::string_view value_or_model) {
    const float w = p_max.x - p_min.x;
    const float h = p_max.y - p_min.y;
    const ImVec2 c(p_min.x + w * 0.5f, p_min.y + h * 0.5f);

    if (type == "R") {
        // Axial resistor with realistic 4 color bands
        dl->AddLine(ImVec2(p_min.x + 8.0f, c.y), ImVec2(p_max.x - 8.0f, c.y), IM_COL32(195, 202, 214, 255), 2.2f);
        const float bw = w * 0.48f;
        const float bh = h * 0.34f;
        const ImVec2 b0(c.x - bw * 0.5f, c.y - bh * 0.5f);
        const ImVec2 b1(c.x + bw * 0.5f, c.y + bh * 0.5f);
        dl->AddRectFilled(b0, b1, IM_COL32(216, 178, 126, 255), 4.0f);
        dl->AddRect(b0, b1, IM_COL32(150, 118, 76, 255), 4.0f);

        double ohms = 10000.0;
        (void)layout::parse_engineering_value(value_or_model, ohms);
        const auto bands = resistor_color_bands(ohms);
        const float xs[4] = {0.18f, 0.36f, 0.54f, 0.78f};
        for (int i = 0; i < 4; ++i) {
            const float x = b0.x + bw * xs[i];
            dl->AddRectFilled(ImVec2(x, b0.y + 1.0f), ImVec2(x + 3.5f, b1.y - 1.0f), bands[i]);
        }
    } else if (type == "C") {
        if (footprint == "CERAMIC") {
            // Yellow ceramic disc capacitor
            dl->AddLine(ImVec2(c.x - 6.0f, c.y + 4.0f), ImVec2(c.x - 6.0f, p_max.y - 5.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddLine(ImVec2(c.x + 6.0f, c.y + 4.0f), ImVec2(c.x + 6.0f, p_max.y - 5.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddCircleFilled(ImVec2(c.x, c.y - 3.0f), h * 0.30f, IM_COL32(232, 176, 52, 255), 20);
            dl->AddCircle(ImVec2(c.x, c.y - 3.0f), h * 0.30f, IM_COL32(168, 120, 28, 255), 20, 1.5f);
        } else if (footprint == "ELECTROLYTIC") {
            // Dark radial electrolytic cylinder with light negative stripe
            dl->AddLine(ImVec2(c.x - 5.0f, c.y + 6.0f), ImVec2(c.x - 5.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddLine(ImVec2(c.x + 5.0f, c.y + 6.0f), ImVec2(c.x + 5.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            const ImVec2 b0(c.x - 11.0f, c.y - 14.0f);
            const ImVec2 b1(c.x + 11.0f, c.y + 10.0f);
            dl->AddRectFilled(b0, b1, IM_COL32(34, 42, 62, 255), 4.0f);
            dl->AddRectFilled(ImVec2(b1.x - 5.0f, b0.y + 1.0f), ImVec2(b1.x - 1.0f, b1.y - 1.0f), IM_COL32(215, 224, 238, 220), 1.0f);
            dl->AddRect(b0, b1, IM_COL32(82, 94, 122, 255), 4.0f);
        } else {
            // WIMA-style red film box capacitor
            dl->AddLine(ImVec2(c.x - 8.0f, c.y + 6.0f), ImVec2(c.x - 8.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddLine(ImVec2(c.x + 8.0f, c.y + 6.0f), ImVec2(c.x + 8.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            const ImVec2 b0(c.x - 15.0f, c.y - 12.0f);
            const ImVec2 b1(c.x + 15.0f, c.y + 8.0f);
            dl->AddRectFilled(b0, b1, IM_COL32(198, 46, 46, 255), 2.5f);
            dl->AddRect(b0, b1, IM_COL32(235, 92, 92, 255), 2.5f);
        }
    } else if (type == "Diode") {
        if (footprint == "LED-5MM") {
            dl->AddLine(ImVec2(c.x - 4.0f, c.y + 4.0f), ImVec2(c.x - 4.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddLine(ImVec2(c.x + 4.0f, c.y + 4.0f), ImVec2(c.x + 4.0f, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
            dl->AddCircleFilled(ImVec2(c.x, c.y - 3.0f), 11.0f, IM_COL32(235, 52, 52, 235), 20);
            dl->AddCircleFilled(ImVec2(c.x - 3.0f, c.y - 6.0f), 3.0f, IM_COL32(255, 190, 190, 200), 10);
        } else {
            dl->AddLine(ImVec2(p_min.x + 8.0f, c.y), ImVec2(p_max.x - 8.0f, c.y), IM_COL32(195, 202, 214, 255), 2.0f);
            const ImVec2 b0(c.x - 14.0f, c.y - 6.0f);
            const ImVec2 b1(c.x + 14.0f, c.y + 6.0f);
            const ImU32 body = (footprint == "DO-7") ? IM_COL32(196, 138, 72, 230) : IM_COL32(42, 46, 54, 255);
            dl->AddRectFilled(b0, b1, body, 2.5f);
            dl->AddRectFilled(ImVec2(b1.x - 6.0f, b0.y), ImVec2(b1.x - 2.0f, b1.y), IM_COL32(226, 232, 240, 255));
        }
    } else if (type == "OpAmp" || type == "IC") {
        // Black DIP-8 IC with notch, Pin 1 dot, and 4 pins per side
        const ImVec2 b0(c.x - 20.0f, c.y - 12.0f);
        const ImVec2 b1(c.x + 20.0f, c.y + 12.0f);
        for (int i = 0; i < 4; ++i) {
            const float px = b0.x + 5.0f + static_cast<float>(i) * 10.0f;
            dl->AddRectFilled(ImVec2(px - 1.5f, b0.y - 5.0f), ImVec2(px + 1.5f, b0.y), IM_COL32(200, 206, 218, 255));
            dl->AddRectFilled(ImVec2(px - 1.5f, b1.y), ImVec2(px + 1.5f, b1.y + 5.0f), IM_COL32(200, 206, 218, 255));
        }
        dl->AddRectFilled(b0, b1, IM_COL32(26, 28, 34, 255), 2.5f);
        dl->AddRect(b0, b1, IM_COL32(82, 88, 102, 255), 2.5f);
        // Pin 1 notch on left edge & dot at bottom-left
        dl->AddCircleFilled(ImVec2(b0.x + 1.0f, c.y), 4.0f, IM_COL32(58, 64, 76, 255), 12);
        dl->AddCircleFilled(ImVec2(b0.x + 5.0f, b1.y - 4.0f), 2.0f, IM_COL32(225, 230, 240, 255), 10);
    } else if (type == "Triode") {
        // Glowing glass vacuum tube miniature
        for (int i = -1; i <= 1; ++i) {
            const float px = c.x + static_cast<float>(i) * 5.0f;
            dl->AddLine(ImVec2(px, c.y + 8.0f), ImVec2(px, p_max.y - 3.0f), IM_COL32(204, 210, 222, 255), 1.8f);
        }
        dl->AddCircleFilled(ImVec2(c.x, c.y - 2.0f), 11.5f, IM_COL32(245, 158, 11, 45), 22);
        dl->AddRectFilled(ImVec2(c.x - 8.5f, c.y - 13.0f), ImVec2(c.x + 8.5f, c.y + 8.0f), IM_COL32(34, 30, 28, 220), 7.0f);
        dl->AddRect(ImVec2(c.x - 8.5f, c.y - 13.0f), ImVec2(c.x + 8.5f, c.y + 8.0f), IM_COL32(245, 178, 72, 220), 7.0f, 0, 1.4f);
        // Warm orange heater glow inside tube
        dl->AddCircleFilled(ImVec2(c.x, c.y + 1.0f), 4.0f, IM_COL32(251, 146, 60, 220), 12);
        dl->AddLine(ImVec2(c.x - 4.5f, c.y - 6.0f), ImVec2(c.x + 4.5f, c.y - 6.0f), IM_COL32(215, 222, 236, 235), 2.0f);
    } else if (type == "BJT" || type == "JFET") {
        // TO-92 semi-circle transistor
        for (int i = -1; i <= 1; ++i) {
            const float px = c.x + static_cast<float>(i) * 6.0f;
            dl->AddLine(ImVec2(px, c.y + 4.0f), ImVec2(px, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 1.8f);
        }
        dl->AddCircleFilled(ImVec2(c.x, c.y - 2.0f), 11.0f, IM_COL32(34, 38, 46, 255), 18);
        dl->AddRectFilled(ImVec2(c.x - 11.0f, c.y + 2.0f), ImVec2(c.x + 11.0f, c.y + 7.0f), IM_COL32(46, 52, 64, 255), 1.0f);
        dl->AddCircle(ImVec2(c.x, c.y - 2.0f), 11.0f, IM_COL32(95, 104, 120, 255), 18, 1.2f);
    } else if (type == "Pot") {
        // Rotary potentiometer
        for (int i = -1; i <= 1; ++i) {
            const float px = c.x + static_cast<float>(i) * 7.0f;
            dl->AddLine(ImVec2(px, c.y + 8.0f), ImVec2(px, p_max.y - 4.0f), IM_COL32(195, 202, 214, 255), 2.0f);
        }
        dl->AddCircleFilled(ImVec2(c.x, c.y - 2.0f), 12.0f, IM_COL32(44, 130, 152, 255), 22);
        dl->AddCircle(ImVec2(c.x, c.y - 2.0f), 12.0f, IM_COL32(110, 204, 224, 255), 22, 1.5f);
        dl->AddLine(ImVec2(c.x, c.y - 2.0f), ImVec2(c.x + 6.0f, c.y - 8.0f), IM_COL32(245, 248, 255, 255), 2.2f);
    } else {
        // Jack / Power terminal
        ImU32 col = IM_COL32(99, 102, 241, 255);
        if (value_or_model == "in") col = IM_COL32(34, 197, 94, 255);
        else if (value_or_model == "out") col = IM_COL32(245, 158, 11, 255);
        else if (value_or_model == "vcc") col = IM_COL32(239, 68, 68, 255);
        else if (value_or_model == "0") col = IM_COL32(59, 130, 246, 255);
        dl->AddCircleFilled(c, 10.0f, col, 18);
        dl->AddCircle(c, 10.0f, IM_COL32(240, 244, 250, 220), 18, 1.5f);
        dl->AddCircleFilled(c, 4.0f, IM_COL32(16, 18, 22, 255), 12);
    }
}

std::vector<BomEntry> build_bom_from_netlist(const layout::LayoutNetlist& netlist) {
    struct Key {
        std::string type;
        std::string value_display;
        std::string footprint;
        auto operator<=>(const Key&) const = default;
    };

    std::map<Key, std::vector<std::string>> grouped;
    for (const auto& comp : netlist.components) {
        const std::string pretty_val = format_value_label(comp.type, comp.value_label);
        const std::string fp = infer_footprint(comp.type, comp.value_label);
        grouped[Key{comp.type, pretty_val, fp}].push_back(comp.id);
    }

    std::vector<BomEntry> out;
    out.reserve(grouped.size());
    for (const auto& [k, ids] : grouped) {
        std::string designators;
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (i > 0) designators += ", ";
            designators += ids[i];
        }
        out.push_back(BomEntry{
            .type = k.type,
            .value_display = k.value_display,
            .footprint = k.footprint,
            .quantity = static_cast<int>(ids.size()),
            .designators = std::move(designators),
        });
    }
    return out;
}

std::string format_bom_plain_text(const std::vector<BomEntry>& bom, std::string_view project_name) {
    std::ostringstream ss;
    ss << "ToneGrid BOM - " << (project_name.empty() ? "Untitled Pedal" : project_name) << "\n";
    ss << "==================================================\n";
    int total_parts = 0;
    for (const auto& row : bom) {
        ss << row.type << " | " << row.value_display << " (" << row.footprint << ") x "
           << row.quantity << "  [" << row.designators << "]\n";
        total_parts += row.quantity;
    }
    ss << "--------------------------------------------------\n";
    ss << "Total Parts: " << total_parts << "\n";
    return ss.str();
}

std::string format_bom_csv(const std::vector<BomEntry>& bom) {
    std::ostringstream ss;
    ss << "Type,Value,Footprint,Quantity,Designators\n";
    for (const auto& row : bom) {
        ss << "\"" << row.type << "\",\"" << row.value_display << "\",\""
           << row.footprint << "\"," << row.quantity << ",\"" << row.designators << "\"\n";
    }
    return ss.str();
}

} // namespace tonegrid::ui
