#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "imgui.h"
#include "tonegrid/layout/board.hpp"

namespace tonegrid::ui {

enum class PartCategory : std::uint8_t {
    All = 0,
    Passives = 1,
    Semiconductors = 2,
    ICs = 3,
    PotsAndJacks = 4,
};

struct CatalogPart {
    const char* key = "";
    const char* display_name = "";
    const char* short_spec = "";
    const char* type = "";          // "R", "C", "Pot", "Diode", "OpAmp", "BJT", "JFET", "IC", "Terminal"
    const char* default_value = ""; // e.g. "10k", "47nF", "1N4148", "TL072"
    const char* footprint = "";     // "AXIAL", "CERAMIC", "FILM", "ELECTROLYTIC", "DIP-8", "TO-92", "POT-3", "JACK"
    const char* id_prefix = "";     // "R", "C", "D", "Q", "U", "VR", "J"
    PartCategory category = PartCategory::Passives;
};

struct BomEntry {
    std::string type;
    std::string value_display;
    std::string footprint;
    int quantity = 0;
    std::string designators; // e.g. "R1, R2, R4"
};

[[nodiscard]] const std::vector<CatalogPart>& component_catalog();

// Formats a value cleanly for BOM & Canvas labels (e.g. 4700 -> "4.7 kOhm", 47e-9 -> "47 nF").
[[nodiscard]] std::string format_engineering_value(std::string_view type, double numeric_val);
[[nodiscard]] std::string format_value_label(std::string_view type, std::string_view raw_value);

// Computes standard EIA 4-band resistor colors [digit1, digit2, multiplier, tolerance(gold)].
[[nodiscard]] std::array<ImU32, 4> resistor_color_bands(double ohms) noexcept;

// Infers default footprint from component type and value (e.g. Ceramic vs Film vs Electrolytic cap).
[[nodiscard]] std::string infer_footprint(std::string_view type, std::string_view raw_value);

// Draws a realistic vector miniature thumbnail for a component inside [p_min, p_max].
void draw_component_thumbnail(
    ImDrawList* dl,
    ImVec2 p_min,
    ImVec2 p_max,
    std::string_view type,
    std::string_view footprint,
    std::string_view value_or_model);

// Builds auto-grouped Bill of Materials (BOM) from a LayoutNetlist.
[[nodiscard]] std::vector<BomEntry> build_bom_from_netlist(const layout::LayoutNetlist& netlist);
[[nodiscard]] std::string format_bom_plain_text(const std::vector<BomEntry>& bom, std::string_view project_name);
[[nodiscard]] std::string format_bom_csv(const std::vector<BomEntry>& bom);

} // namespace tonegrid::ui
