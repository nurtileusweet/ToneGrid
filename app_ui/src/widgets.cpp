#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui.h"

namespace tonegrid::ui {

bool draw_rotary_knob(
    const char* id,
    const char* label,
    float* value,
    float min_value,
    float max_value,
    float default_value,
    float radius,
    const char* format) {
    if (value == nullptr || max_value <= min_value) {
        return false;
    }

    ImGui::PushID(id);
    ImGui::BeginGroup();

    const float diameter = radius * 2.0f;
    const float line_h = ImGui::GetTextLineHeight();
    const float group_w = std::max(diameter + 16.0f, ImGui::CalcTextSize(label).x + 8.0f);

    // Centered label above knob
    const float label_w = ImGui::CalcTextSize(label).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (group_w - label_w) * 0.5f);
    ImGui::TextUnformatted(label);

    // Knob interactive hit region
    const float knob_x_offset = (group_w - diameter) * 0.5f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + knob_x_offset);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 center(pos.x + radius, pos.y + radius);

    ImGui::InvisibleButton("##knob_btn", ImVec2(diameter, diameter));
    const bool is_active = ImGui::IsItemActive();
    const bool is_hovered = ImGui::IsItemHovered();

    bool changed = false;
    if (is_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *value = std::clamp(default_value, min_value, max_value);
        changed = true;
    } else if (is_active) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseDelta.y != 0.0f) {
            const float sensitivity = io.KeyShift ? 0.0012f : 0.0045f;
            const float delta = -io.MouseDelta.y * sensitivity * (max_value - min_value);
            const float next = std::clamp(*value + delta, min_value, max_value);
            if (next != *value) {
                *value = next;
                changed = true;
            }
        }
    }

    const float norm = std::clamp((*value - min_value) / (max_value - min_value), 0.0f, 1.0f);
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kAngleMin = kPi * 0.75f;  // 7 o'clock
    constexpr float kAngleMax = kPi * 2.25f;  // 5 o'clock
    const float angle = kAngleMin + norm * (kAngleMax - kAngleMin);

    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Outer track arc (background)
    const float track_r = radius - 2.0f;
    dl->PathArcTo(center, track_r, kAngleMin, kAngleMax, 28);
    dl->PathStroke(IM_COL32(48, 54, 66, 255), ImDrawFlags_None, 3.5f);

    // Active value arc (amber/teal highlight)
    if (norm > 0.005f) {
        dl->PathArcTo(center, track_r, kAngleMin, angle, 28);
        const ImU32 arc_col = is_active ? IM_COL32(255, 196, 68, 255) : IM_COL32(72, 198, 235, 255);
        dl->PathStroke(arc_col, ImDrawFlags_None, 3.5f);
    }

    // Knob metallic body
    const float body_r = radius * 0.74f;
    const ImU32 body_col = is_active
                               ? IM_COL32(62, 68, 82, 255)
                               : (is_hovered ? IM_COL32(52, 58, 70, 255) : IM_COL32(40, 45, 55, 255));
    dl->AddCircleFilled(center, body_r, body_col, 32);
    dl->AddCircle(center, body_r, IM_COL32(92, 102, 120, 255), 32, 1.5f);

    // Indicator pointer line
    const float cos_a = std::cos(angle);
    const float sin_a = std::sin(angle);
    const ImVec2 p0(center.x + cos_a * (body_r * 0.25f), center.y + sin_a * (body_r * 0.25f));
    const ImVec2 p1(center.x + cos_a * (body_r * 0.88f), center.y + sin_a * (body_r * 0.88f));
    dl->AddLine(p0, p1, IM_COL32(245, 248, 255, 255), 2.5f);

    // Value text below knob
    char val_buf[32];
    std::snprintf(val_buf, sizeof(val_buf), format, *value * 10.0f); // Classic 0.0 .. 10.0 pedal scale
    const float val_w = ImGui::CalcTextSize(val_buf).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (group_w - val_w) * 0.5f);
    ImGui::TextDisabled("%s", val_buf);
    (void)line_h;

    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}

} // namespace tonegrid::ui
