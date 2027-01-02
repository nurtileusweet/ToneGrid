#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "tonegrid/layout/board.hpp"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::layout {

enum class EnclosureType : std::uint8_t {
    Hammond1590B = 0,  // 60.5 x 112.5 mm
    Hammond1590BB = 1, // 94.5 x 120.0 mm
};

struct SchematicPlacementHint {
    float gx = 0.0f;
    float gy = 0.0f;
    int rotation = 0; // 0, 90, 180, 270 degrees
};

// Generates a 1:1 physical-millimeter SVG (exact 2.54 mm hole pitch) of a Stripboard layout.
// Set `mirrored_copper_side = true` to produce a horizontally mirrored bottom-view cut guide
// ready to print at 100% scale and tape directly onto the copper strips.
[[nodiscard]] std::string export_stripboard_svg(
    const Board& board,
    const LayoutNetlist& netlist,
    bool mirrored_copper_side = false);

// Generates a 1:1 physical-millimeter printable drill template SVG for a 1590B or 1590BB
// aluminum pedal enclosure, automatically laying out all potentiometers from `netlist`
// alongside footswitch, LED, and jack drill callouts + a 50 mm print calibration ruler.
[[nodiscard]] std::string export_enclosure_drill_svg(
    const LayoutNetlist& netlist,
    EnclosureType enclosure = EnclosureType::Hammond1590B);

// Generates a clean printable IEEE vector SVG schematic of a .psim project.
// If `layout_hints` is provided (from the Design canvas), component positions and rotations
// match the user's schematic arrangement verbatim; otherwise uses signal-flow auto-layout.
[[nodiscard]] std::string export_schematic_svg(
    const PsimProject& project,
    const std::unordered_map<std::string, SchematicPlacementHint>* layout_hints = nullptr);

} // namespace tonegrid::layout
