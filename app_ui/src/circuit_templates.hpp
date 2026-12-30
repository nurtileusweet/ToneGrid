#pragma once

#include <string>
#include <vector>

#include "schematic_view.hpp"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

inline constexpr const char* kTemplateDragDropPayload = "TONEGRID_CIRCUIT_TEMPLATE";

struct CircuitTemplate {
    const char* key = "";
    const char* name = "";
    const char* category = ""; // "Filter", "Tone", "Clipper", "Power", "Tube", "Utility"
    const char* summary = "";
    double recommended_supply_v = 0.0; // > 0 if template recommends updating supply voltage (e.g. 18V or 250V)
};

[[nodiscard]] const std::vector<CircuitTemplate>& circuit_templates();

// Stamps template `template_index` into `project` at schematic position `(drop_gx, drop_gy)`.
// Automatically generates unique component designators (R12, C5, V2, ...) and unique internal nets
// so multiple templates can be dropped cleanly on the same sheet without ID/net collisions.
// If `override_in_net` / `override_out_net` are non-empty (e.g. during in-place Replace with Template),
// connects the template's entry/exit directly to those nets to preserve surrounding circuit wiring.
std::string stamp_template_into_project(
    int template_index,
    layout::PsimProject& project,
    SchematicViewport& schematic_viewport,
    float drop_gx,
    float drop_gy,
    const std::string& override_in_net = "",
    const std::string& override_out_net = "");

} // namespace tonegrid::ui
