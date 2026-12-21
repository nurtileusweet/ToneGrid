#pragma once

namespace tonegrid::ui {

// Draws a tactile pro-audio rotary pedal knob using ImDrawList.
// Supports vertical drag, Shift-drag for fine tuning, and double-click to reset to default_value.
bool draw_rotary_knob(
    const char* id,
    const char* label,
    float* value,
    float min_value,
    float max_value,
    float default_value,
    float radius = 26.0f,
    const char* format = "%.1f");

} // namespace tonegrid::ui
