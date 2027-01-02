#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"
#include "tonegrid/dsp/meter.hpp"
#include "tonegrid/dsp/spice/netlist.hpp"
#include "tonegrid/layout/board.hpp"

namespace tonegrid::ui {

struct Win32ShellState {
    ID3D11Device* d3d_device = nullptr;
    ID3D11DeviceContext* d3d_context = nullptr;
    IDXGISwapChain* swap_chain = nullptr;
    ID3D11RenderTargetView* main_rtv = nullptr;
    bool swap_chain_occluded = false;
    UINT resize_width = 0;
    UINT resize_height = 0;

    static constexpr int kBaseTitleBarHeightPx = 48;
    float dpi_scale = 1.0f;
    float pending_dpi_scale = 0.0f;
    bool close_requested = false;
    bool allow_immediate_destroy = false;
    bool audio_devices_changed = false;
    ULONGLONG audio_devices_changed_tick = 0;
    std::vector<std::wstring> dropped_files;
    std::vector<RECT> topbar_interactive_rects;
};

extern Win32ShellState g_shell;

[[nodiscard]] int current_titlebar_height_px() noexcept;
void record_topbar_item();

void create_render_target();
void cleanup_render_target();
bool create_device_d3d(HWND hwnd);
void cleanup_device_d3d();

LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

[[nodiscard]] std::string wide_to_utf8(const std::wstring& wide);
[[nodiscard]] std::wstring open_file_dialog(HWND owner, const wchar_t* filter, const wchar_t* title);
[[nodiscard]] std::wstring save_file_dialog(HWND owner, const wchar_t* filter, const wchar_t* def_ext, const wchar_t* title);
[[nodiscard]] bool contains_case_insensitive(const char* haystack, const char* needle);
[[nodiscard]] std::filesystem::path resolve_assets_dir();

void draw_tonegrid_logo_badge(ImDrawList* dl, ImVec2 origin, float size);
[[nodiscard]] std::vector<std::filesystem::path> scan_builtin_circuit_presets(const std::filesystem::path& assets_dir);
[[nodiscard]] layout::LayoutNetlist circuit_to_layout_netlist(const dsp::spice::CircuitNetlist& src);
[[nodiscard]] std::string format_time_mmss(double seconds);
void draw_vu_meter(
    const char* label,
    const dsp::MeterSnapshot& meter,
    ImFont* mono_font,
    float width,
    float height);

} // namespace tonegrid::ui
