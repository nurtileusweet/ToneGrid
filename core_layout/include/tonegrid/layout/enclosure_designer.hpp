#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tonegrid/layout/board.hpp"

namespace tonegrid::layout {

enum class PedalBoxSize : std::uint8_t {
    Box1590B = 0,  // 60.5 x 112.5 mm
    Box1590BB = 1, // 94.5 x 120.0 mm
    Box125B = 2,   // 66.5 x 122.0 mm (tall 1590B, top-mount friendly)
};

enum class KnobStyle : std::uint8_t {
    Davies1900H = 0, // Classic fluted skirtless (13 mm)
    MxrFluted = 1,   // Standard MXR/Boss (19 mm)
    ChickenHead = 2, // Vintage amp pointer (22 mm)
};

struct EnclosureDesignConfig {
    PedalBoxSize box_size = PedalBoxSize::Box1590B;
    KnobStyle knob_style = KnobStyle::MxrFluted;
    std::string paint_hex = "#1E293B";  // Powder-coat body color
    std::string accent_hex = "#F59E0B"; // Graphics / label accent
    std::string text_hex = "#F8FAFC";   // Primary ink color
    std::string title = "ToneGrid Drive";
    std::string subtitle = "HANDWIRED ANALOG";
    std::string font_family = "Arial,sans-serif";
    bool include_led = true;
    bool include_qr = true;
    std::string qr_payload;
};

struct EnclosureClearanceReport {
    bool fits = true;
    double enclosure_w_mm = 60.5;
    double enclosure_h_mm = 112.5;
    double board_w_mm = 0.0;
    double board_h_mm = 0.0;
    double min_knob_gap_mm = 0.0;
    std::vector<std::string> warnings;
};

// Checks mechanical clearance of knobs, 3PDT footswitch, internal walls, and stripboard footprint.
[[nodiscard]] EnclosureClearanceReport check_enclosure_clearance(
    const EnclosureDesignConfig& cfg,
    const LayoutNetlist& netlist,
    int stripboard_cols,
    int stripboard_rows);

// Exports a 1:1 physical-millimeter printable pedal face decal + drill guide SVG (1590B / 1590BB / 125B).
[[nodiscard]] std::string export_enclosure_decal_svg(
    const EnclosureDesignConfig& cfg,
    const LayoutNetlist& netlist);

} // namespace tonegrid::layout
