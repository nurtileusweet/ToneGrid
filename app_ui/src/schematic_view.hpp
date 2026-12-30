#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

enum class SchematicTool : std::uint8_t {
    Select = 0,
    Wire = 1,
};

struct SchematicPlacement {
    float gx = 0.0f; // Schematic grid units (1 unit = 24 px at zoom 1.0)
    float gy = 0.0f;
    int rotation = 0; // 0, 90, 180, 270 degrees
};

struct SchematicViewport {
    ImVec2 pan{120.0f, 180.0f};
    float zoom = 1.0f;
    bool paper_mode = true; // True = bright graph paper ("как на бумажке"), False = dark CAD blueprint
    bool show_net_labels = true;
    SchematicTool tool = SchematicTool::Select;
    std::string selected_component_id;

    // Per-component schematic positions (keyed by component id)
    std::unordered_map<std::string, SchematicPlacement> placements;
    bool needs_auto_fit = true;

    // Interactive dragging state
    bool dragging = false;
    std::string dragging_id;
    ImVec2 drag_start_mouse{};
    float drag_orig_gx = 0.0f;
    float drag_orig_gy = 0.0f;

    // Interactive wire drawing state (pin -> pin)
    bool has_wire_start = false;
    std::string wire_start_comp_id;
    std::size_t wire_start_pin_idx = 0;

    // Context menu target pin (right-click pin to tie to GND/VCC/IN/OUT or detach)
    std::string ctx_comp_id;
    std::size_t ctx_pin_idx = 0;
};

struct SchematicEditResult {
    bool project_mutated = false; // Electrical or topology edit -> rebuild SPICE & board
    int dropped_catalog_index = -1;
    int dropped_template_index = -1;
    float dropped_gx = 0.0f;
    float dropped_gy = 0.0f;
    std::string deleted_component_id;
    std::string status_message;
};

// Automatically arranges all components in `project` into a readable left-to-right
// signal-flow schematic from IN to OUT with shunt parts oriented vertically toward GND.
void auto_arrange_schematic(
    const layout::PsimProject& project,
    SchematicViewport& viewport);

// Draws the interactive IEEE schematic canvas (Paper or Dark Blueprint style).
// Supports:
//  - Drag-and-drop from the left Component Catalog onto the schematic grid
//  - Click-drag repositioning, R to rotate 90 deg, Delete to remove component
//  - Wire tool (click pin A -> click pin B to connect nets with orthogonal routing)
//  - Right-click any pin to connect directly to GND (0), VCC, IN, OUT, or disconnect
//  - Hover net highlighting and pin tooltips
SchematicEditResult draw_interactive_schematic_canvas(
    layout::PsimProject& project,
    SchematicViewport& viewport,
    ImVec2 canvas_size);

} // namespace tonegrid::ui
