#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "imgui.h"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

enum class SchematicTool : std::uint8_t {
    Select = 0,
    Wire = 1,
    Probe = 2,
};

struct SchematicNodeTelemetry {
    float dc_bias_v = 0.0f;
    float vpp = 0.0f;
    bool clipping = false;
};

struct SchematicTelemetryOverlay {
    bool valid = false;
    std::unordered_map<std::string, SchematicNodeTelemetry> nets;
    std::string active_wave_net;
    std::array<float, 256> waveform{};
};

struct SchematicPlacement {
    float gx = 0.0f; // Schematic grid units (1 unit = 24 px at zoom 1.0)
    float gy = 0.0f;
    int rotation = 0; // 0, 90, 180, 270 degrees
};

struct SchematicClipboardItem {
    layout::PsimComponent comp;
    float rel_gx = 0.0f;
    float rel_gy = 0.0f;
    int rotation = 0;
};

struct SchematicViewport {
    ImVec2 pan{120.0f, 180.0f};
    float zoom = 1.0f;
    bool paper_mode = true; // True = bright graph paper ("как на бумажке"), False = dark CAD blueprint
    bool show_net_labels = true;
    bool heatmap_enabled = false;
    std::string probed_net_name;
    SchematicTool tool = SchematicTool::Select;
    std::string selected_component_id;              // Primary selected item (shown in Properties)
    std::unordered_set<std::string> selected_ids;   // Full multi-selection set (box select / Shift+click)

    // Per-component schematic positions (keyed by component id)
    std::unordered_map<std::string, SchematicPlacement> placements;
    bool needs_auto_fit = true;

    // Interactive multi-component dragging state
    bool dragging = false;
    bool drag_undo_pushed = false;
    ImVec2 drag_start_mouse{};
    std::unordered_map<std::string, ImVec2> drag_orig_positions;

    // Interactive marquee box-selection state (left-drag on empty canvas)
    bool box_selecting = false;
    ImVec2 box_start_screen{};

    // Interactive wire drawing state (pin -> pin)
    bool has_wire_start = false;
    std::string wire_start_comp_id;
    std::size_t wire_start_pin_idx = 0;

    // Internal schematic clipboard (Ctrl+C / Ctrl+V / Ctrl+D)
    std::vector<SchematicClipboardItem> clipboard;

    // Context menu targets (pin, component, or empty canvas)
    std::string ctx_comp_id;
    std::size_t ctx_pin_idx = 0;
    ImVec2 ctx_click_grid{};
};

struct SchematicEditResult {
    bool project_mutated = false; // Electrical or topology edit -> rebuild SPICE & board
    bool probe_net_changed = false;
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
//  - Click, Shift+Click, and marquee box-selection + Ctrl+A select all
//  - Multi-component drag moving, R rotate, Delete, Ctrl+C/V copy/paste, Ctrl+D duplicate
//  - Right-click Component: Quick Change Value/Model, Replace with Template (spliced in-place!), Copy/Dup/Rotate/Delete
//  - Right-click Empty Canvas: Paste, Insert Template Here, Add Part Here, Select All, Auto-Arrange
//  - Right-click Pin: Connect to GND (0), VCC, IN, OUT, or Disconnect
//  - Optional `on_before_mutate` callback invoked right before any state-modifying edit (for Ctrl+Z Undo!)
SchematicEditResult draw_interactive_schematic_canvas(
    layout::PsimProject& project,
    SchematicViewport& viewport,
    ImVec2 canvas_size,
    const std::function<void()>& on_before_mutate = nullptr,
    const SchematicTelemetryOverlay* telemetry = nullptr);

} // namespace tonegrid::ui
