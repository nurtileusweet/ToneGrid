#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "tonegrid/layout/board.hpp"
#include "tonegrid/layout/validator.hpp"

namespace tonegrid::ui {

inline constexpr const char* kCatalogDragDropPayload = "TONEGRID_CATALOG_PART";

enum class CanvasTool : std::uint8_t {
    Select = 0,
    Wire = 1,
    TrackCut = 2,
    Continuity = 3,
};

struct CanvasViewport {
    ImVec2 pan{80.0f, 70.0f};
    float zoom = 1.0f;
    bool show_labels = true;
    bool show_values = false; // Compact ID by default; auto-expands at high zoom or when checked
    CanvasTool tool = CanvasTool::Select;
    std::string selected_component_id;

    // Interactive wire drawing state
    bool has_wire_start = false;
    layout::GridPos wire_start{};

    // Interactive component dragging state
    bool dragging_component = false;
    std::string dragging_id;
    layout::GridPos drag_anchor_hole{};
    std::vector<layout::GridPos> drag_orig_pins;

    // v2.0.0 Continuity Probe ("Режим прозвонки"), Voltage Heatmap & Step-by-Step Build Guide
    int continuity_island_id = -1;
    std::string continuity_net_name;
    bool heatmap_enabled = false;
    std::unordered_map<std::string, float> net_heat_0_to_1; // Net name -> normalized heat (0..1)
    bool build_guide_enabled = false;
    int build_guide_step = 0; // 0=Cuts, 1=Jumpers, 2=ICs, 3=Resistors, 4=Caps, 5=Diodes/Transistors, 6=Pots/Off-Board
};

struct CanvasEditResult {
    bool board_mutated = false;
    bool continuity_beep_triggered = false;
    int dropped_catalog_index = -1;
    layout::GridPos dropped_hole{};
    std::string deleted_component_id;
    std::string status_message;
};

// Rotates a component 90 degrees clockwise around its first pin (clamped to board bounds).
bool rotate_component_90_cw(layout::Board& board, std::string_view component_id);

// Draws an interactive infinite-canvas Stripboard or Breadboard constructor using ImDrawList.
// Supports:
//  - Mouse-wheel zoom around cursor & middle/right-mouse pan
//  - Drag-and-Drop from component catalog with hole-grid snapping
//  - Click-drag repositioning of placed components (Select tool)
//  - Key 'R' to rotate selected component, Key 'Delete' to delete selected component
//  - Wire Tool (click hole A -> click hole B with live rubber-band preview; right-click jumper to remove)
//  - Track Cut Tool on Stripboard (click hole to toggle copper cut)
//  - Full electrical-node hover highlighting
CanvasEditResult draw_interactive_board_canvas(
    layout::Board& board,
    const layout::ValidationResult& validation,
    CanvasViewport& viewport,
    ImVec2 canvas_size);

// Builds sample valid test layouts (Stripboard & Breadboard) for visual inspection.
[[nodiscard]] layout::LayoutNetlist make_sample_layout_netlist();
[[nodiscard]] layout::Board make_sample_stripboard_layout();
[[nodiscard]] layout::Board make_sample_breadboard_layout();

} // namespace tonegrid::ui
