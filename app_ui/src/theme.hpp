#pragma once

#include "imgui.h"

namespace tonegrid::ui {

struct ThemeFonts {
    ImFont* regular = nullptr;
    ImFont* semibold = nullptr;
    ImFont* mono = nullptr;
};

namespace colors {
inline constexpr ImU32 kBgCanvas      = IM_COL32(11, 11, 13, 255);     // #0B0B0D
inline constexpr ImU32 kBgPanel       = IM_COL32(20, 20, 24, 255);     // #141418
inline constexpr ImU32 kBgInput       = IM_COL32(29, 29, 36, 255);     // #1D1D24
inline constexpr ImU32 kBorder        = IM_COL32(42, 42, 51, 255);     // #2A2A33
inline constexpr ImU32 kTextPrimary   = IM_COL32(243, 244, 246, 255);  // #F3F4F6
inline constexpr ImU32 kTextMuted     = IM_COL32(142, 142, 154, 255);  // #8E8E9A
inline constexpr ImU32 kAccent        = IM_COL32(99, 102, 241, 255);   // #6366F1
inline constexpr ImU32 kAccentHover   = IM_COL32(120, 123, 255, 255);
inline constexpr ImU32 kLedGreen      = IM_COL32(34, 197, 94, 255);    // #22C55E
inline constexpr ImU32 kAmber         = IM_COL32(245, 158, 11, 255);
inline constexpr ImU32 kDanger        = IM_COL32(239, 68, 68, 255);
} // namespace colors

// Loads Inter + JetBrains Mono from assets/fonts if available, falling back cleanly
// to Windows Segoe UI + Segoe UI Semibold + Cascadia Mono / Consolas (with Cyrillic & HiDPI scale).
ThemeFonts load_tone3000_fonts(ImGuiIO& io, const char* assets_dir = nullptr, float dpi_scale = 1.0f);

// Applies the studio-dark TONE3000 visual theme to ImGui scaled to the monitor's DPI.
void apply_tone3000_theme(float dpi_scale = 1.0f);

} // namespace tonegrid::ui
