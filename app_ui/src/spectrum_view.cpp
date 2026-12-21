#include "spectrum_view.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "imgui.h"

namespace tonegrid::ui {

void draw_fft_spectrum_overlay(
    const dsp::SpectrumAnalyzer::SpectrumSnapshot& snapshot,
    float height) {
    const float width = std::max(320.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, height);
    ImGui::InvisibleButton("##fft_canvas", size);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p_min = pos;
    const ImVec2 p_max(pos.x + size.x, pos.y + size.y);

    // Plot area margins for axis labels
    constexpr float kPadLeft = 42.0f;
    constexpr float kPadRight = 12.0f;
    constexpr float kPadTop = 10.0f;
    constexpr float kPadBottom = 24.0f;

    const ImVec2 plot_min(p_min.x + kPadLeft, p_min.y + kPadTop);
    const ImVec2 plot_max(p_max.x - kPadRight, p_max.y - kPadBottom);
    const float plot_w = std::max(1.0f, plot_max.x - plot_min.x);
    const float plot_h = std::max(1.0f, plot_max.y - plot_min.y);

    dl->AddRectFilled(p_min, p_max, IM_COL32(20, 23, 29, 255), 5.0f);
    dl->AddRect(p_min, p_max, IM_COL32(58, 66, 80, 255), 5.0f);

    constexpr float kFMin = 40.0f;
    constexpr float kFMax = 12000.0f;
    const float log_f_min = std::log10(kFMin);
    const float log_f_max = std::log10(kFMax);
    constexpr float kDbMin = -90.0f;
    constexpr float kDbMax = 0.0f;

    auto freq_to_x = [&](float hz) -> float {
        const float t = (std::log10(std::clamp(hz, kFMin, kFMax)) - log_f_min) /
                        (log_f_max - log_f_min);
        return plot_min.x + t * plot_w;
    };
    auto db_to_y = [&](float db) -> float {
        const float t = (std::clamp(db, kDbMin, kDbMax) - kDbMin) / (kDbMax - kDbMin);
        return plot_max.y - t * plot_h;
    };

    // Horizontal dB grid lines
    for (int db : {0, -20, -40, -60, -80}) {
        const float y = db_to_y(static_cast<float>(db));
        dl->AddLine(ImVec2(plot_min.x, y), ImVec2(plot_max.x, y), IM_COL32(42, 48, 58, 255), 1.0f);
        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "%d", db);
        dl->AddText(ImVec2(p_min.x + 6.0f, y - 7.0f), IM_COL32(140, 148, 162, 255), lbl);
    }

    // Vertical log-frequency grid lines
    struct FreqTick { float hz; const char* lbl; };
    constexpr std::array<FreqTick, 8> kTicks = {{
        {60.0f, "60"},
        {125.0f, "125"},
        {250.0f, "250"},
        {500.0f, "500"},
        {1000.0f, "1k"},
        {2000.0f, "2k"},
        {4000.0f, "4k"},
        {8000.0f, "8k"},
    }};
    for (const auto& tk : kTicks) {
        const float x = freq_to_x(tk.hz);
        dl->AddLine(ImVec2(x, plot_min.y), ImVec2(x, plot_max.y), IM_COL32(42, 48, 58, 255), 1.0f);
        dl->AddText(ImVec2(x - 10.0f, plot_max.y + 4.0f), IM_COL32(140, 148, 162, 255), tk.lbl);
    }

    constexpr std::size_t N = dsp::SpectrumAnalyzer::kNumLogBins;
    std::array<ImVec2, N> circuit_pts{};
    std::array<ImVec2, N> ref_pts{};
    for (std::size_t i = 0; i < N; ++i) {
        const float x = freq_to_x(snapshot.freqs_hz[i]);
        circuit_pts[i] = ImVec2(x, db_to_y(snapshot.circuit_db[i]));
        ref_pts[i] = ImVec2(x, db_to_y(snapshot.reference_db[i]));
    }

    // Draw Reference trace (Amber/Orange) if reference signal is present
    if (snapshot.has_reference_signal) {
        dl->AddPolyline(
            ref_pts.data(),
            static_cast<int>(N),
            IM_COL32(245, 166, 48, 225),
            ImDrawFlags_None,
            2.2f);
    }

    // Draw Your Circuit trace (Cyan) on top
    dl->AddPolyline(
        circuit_pts.data(),
        static_cast<int>(N),
        IM_COL32(68, 218, 255, 245),
        ImDrawFlags_None,
        2.4f);

    // Legend top-right
    const float lx = plot_max.x - 240.0f;
    const float ly = plot_min.y + 6.0f;
    dl->AddRectFilled(ImVec2(lx - 6.0f, ly - 3.0f), ImVec2(plot_max.x - 4.0f, ly + 18.0f), IM_COL32(16, 18, 24, 200), 4.0f);
    dl->AddLine(ImVec2(lx, ly + 8.0f), ImVec2(lx + 16.0f, ly + 8.0f), IM_COL32(68, 218, 255, 255), 2.5f);
    dl->AddText(ImVec2(lx + 22.0f, ly), IM_COL32(220, 238, 248, 255), "Your Circuit");
    dl->AddLine(ImVec2(lx + 115.0f, ly + 8.0f), ImVec2(lx + 131.0f, ly + 8.0f), IM_COL32(245, 166, 48, 255), 2.5f);
    dl->AddText(ImVec2(lx + 137.0f, ly), IM_COL32(248, 232, 204, 255), "Reference");

    // Band-by-band frequency delta bar
    ImGui::Spacing();
    if (ImGui::BeginTable("##fft_deltas", 4, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Guitar Band", ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn("Your Circuit", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Reference", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Delta (Your - Ref)", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableHeadersRow();

        for (const auto& b : snapshot.bands) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(b.name);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f dB", b.circuit_db);
            ImGui::TableNextColumn();
            if (snapshot.has_reference_signal) {
                ImGui::Text("%.1f dB", b.reference_db);
            } else {
                ImGui::TextDisabled("--");
            }
            ImGui::TableNextColumn();
            if (snapshot.has_reference_signal) {
                const float ad = std::fabs(b.delta_db);
                const ImVec4 col = (ad < 2.0f)
                                       ? ImVec4(0.28f, 0.88f, 0.48f, 1.0f)
                                       : ((ad < 5.0f) ? ImVec4(0.95f, 0.78f, 0.22f, 1.0f)
                                                      : ImVec4(1.0f, 0.36f, 0.30f, 1.0f));
                ImGui::TextColored(col, "%+.1f dB", b.delta_db);
            } else {
                ImGui::TextDisabled("Load/Gen Ref");
            }
        }
        ImGui::EndTable();
    }
}

} // namespace tonegrid::ui
