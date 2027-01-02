#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include "ai_debugger.hpp"
#include "app_platform.hpp"
#include "asset_loader.hpp"
#include "audio_io.hpp"
#include "board_view.hpp"
#include "circuit_templates.hpp"
#include "component_catalog.hpp"
#include "ic_database.hpp"
#include "image_importer.hpp"
#include "resource.h"
#include "schematic_view.hpp"
#include "spectrum_view.hpp"
#include "theme.hpp"
#include "tonegrid_version.hpp"
#include "v2_lab_panels.hpp"
#include "widgets.hpp"
#include "tonegrid/dsp/builtin_irs.hpp"
#include "tonegrid/dsp/di_library.hpp"
#include "tonegrid/dsp/di_player.hpp"
#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/layout/auto_router.hpp"
#include "tonegrid/layout/board.hpp"
#include "tonegrid/layout/psim_project.hpp"
#include "tonegrid/layout/svg_exporter.hpp"
#include "tonegrid/layout/validator.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

enum class WorkspaceMode : std::uint8_t {
    Design = 0,
    Breadboard = 1,
    Stripboard = 2,
    Simulate = 3,
    Lab = 4,
};

ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChain = nullptr;
bool g_swapChainOccluded = false;
UINT g_resizeWidth = 0;
UINT g_resizeHeight = 0;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

// Custom frameless title bar, HiDPI, Drag & Drop, and close-confirmation state
constexpr int kBaseTitleBarHeightPx = 48;
float g_dpiScale = 1.0f;
float g_pendingDpiScale = 0.0f;
bool g_closeRequested = false;
bool g_allowImmediateDestroy = false;
bool g_audioDevicesChanged = false;
ULONGLONG g_audioDevicesChangedTick = 0;
std::vector<std::wstring> g_droppedFiles;
std::vector<RECT> g_topbar_interactive_rects;

[[nodiscard]] int current_titlebar_height_px() noexcept {
    return static_cast<int>(std::lround(static_cast<float>(kBaseTitleBarHeightPx) * g_dpiScale));
}

void record_topbar_item() {
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    g_topbar_interactive_rects.push_back(RECT{
        static_cast<LONG>(mn.x) - 2,
        static_cast<LONG>(mn.y) - 2,
        static_cast<LONG>(mx.x) + 2,
        static_cast<LONG>(mx.y) + 2,
    });
}

void create_render_target() {
    ID3D11Texture2D* back_buffer = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) && back_buffer != nullptr) {
        g_pd3dDevice->CreateRenderTargetView(back_buffer, nullptr, &g_mainRenderTargetView);
        back_buffer->Release();
    }
}

void cleanup_render_target() {
    if (g_mainRenderTargetView != nullptr) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

bool create_device_d3d(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    constexpr UINT create_device_flags = 0;
    D3D_FEATURE_LEVEL feature_level{};
    const D3D_FEATURE_LEVEL feature_level_array[2] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0,
    };

    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, create_device_flags,
        feature_level_array, 2, D3D11_SDK_VERSION, &sd,
        &g_pSwapChain, &g_pd3dDevice, &feature_level, &g_pd3dDeviceContext);

    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, create_device_flags,
            feature_level_array, 2, D3D11_SDK_VERSION, &sd,
            &g_pSwapChain, &g_pd3dDevice, &feature_level, &g_pd3dDeviceContext);
    }
    if (FAILED(res)) return false;

    create_render_target();
    return true;
}

void cleanup_device_d3d() {
    cleanup_render_target();
    if (g_pSwapChain != nullptr) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext != nullptr) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice != nullptr) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
        return 1;
    }
    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            if (IsZoomed(hwnd)) {
                HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi)) {
                    params->rgrc[0] = mi.rcWork;
                }
            }
            return 0;
        }
        break;
    }
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);

        if (!IsZoomed(hwnd)) {
            constexpr int kBorder = 7;
            const bool left = pt.x < kBorder;
            const bool right = pt.x >= rc.right - kBorder;
            const bool top = pt.y < kBorder;
            const bool bottom = pt.y >= rc.bottom - kBorder;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
        }

        if (pt.y >= 0 && pt.y < current_titlebar_height_px()) {
            for (const RECT& r : g_topbar_interactive_rects) {
                if (pt.x >= r.left && pt.x <= r.right && pt.y >= r.top && pt.y <= r.bottom) {
                    return HTCLIENT;
                }
            }
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(1024.0f * g_dpiScale));
        mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(640.0f * g_dpiScale));
        return 0;
    }
    case WM_DPICHANGED: {
        const UINT new_dpi = HIWORD(wParam);
        if (new_dpi > 0) {
            g_pendingDpiScale = static_cast<float>(new_dpi) / 96.0f;
        }
        if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
            SetWindowPos(
                hwnd, nullptr,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFU, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len > 0) {
                std::wstring path(len, L'\0');
                DragQueryFileW(hDrop, i, path.data(), len + 1);
                g_droppedFiles.push_back(std::move(path));
            }
        }
        DragFinish(hDrop);
        return 0;
    }
    case WM_DEVICECHANGE: {
        // Debounce rapid Windows PnP device notifications (~250 ms)
        g_audioDevicesChanged = true;
        g_audioDevicesChangedTick = GetTickCount64();
        return 0;
    }
    case WM_CLOSE: {
        if (!g_allowImmediateDestroy) {
            g_closeRequested = true;
            return 0;
        }
        break;
    }
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        g_resizeWidth = LOWORD(lParam);
        g_resizeHeight = HIWORD(lParam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::string wide_to_utf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring open_file_dialog(HWND owner, const wchar_t* filter, const wchar_t* title) {
    wchar_t file_buf[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = title;
    return (GetOpenFileNameW(&ofn) != FALSE) ? std::wstring(file_buf) : std::wstring();
}

std::wstring save_file_dialog(HWND owner, const wchar_t* filter, const wchar_t* def_ext, const wchar_t* title) {
    wchar_t file_buf[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = def_ext;
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = title;
    return (GetSaveFileNameW(&ofn) != FALSE) ? std::wstring(file_buf) : std::wstring();
}

bool contains_case_insensitive(const char* haystack, const char* needle) {
    if (needle == nullptr || needle[0] == '\0') return true;
    if (haystack == nullptr) return false;
    std::string h(haystack);
    std::string n(needle);
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

std::filesystem::path resolve_assets_dir() {
    wchar_t exe_buf[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    std::error_code ec;
    if (len > 0 && len < MAX_PATH) {
        const std::filesystem::path exe_dir = std::filesystem::path(exe_buf).parent_path();
        const std::filesystem::path candidates[] = {
            exe_dir / L"assets",
            exe_dir.parent_path() / L"assets",
            exe_dir.parent_path().parent_path() / L"assets",
            exe_dir.parent_path().parent_path().parent_path() / L"assets",
        };
        for (const auto& cand : candidates) {
            if (std::filesystem::exists(cand, ec) && std::filesystem::is_directory(cand, ec)) {
                return cand;
            }
        }
    }
#ifdef TONEGRID_ASSETS_DIR
    return std::filesystem::path(TONEGRID_ASSETS_DIR);
#else
    return std::filesystem::path("assets");
#endif
}

void draw_tonegrid_logo_badge(ImDrawList* dl, ImVec2 origin, float size) {
    const ImVec2 p1(origin.x + size, origin.y + size);
    const float r = size * 0.22f;

    // Matte graphite rounded square + metallic hairline border
    dl->AddRectFilled(origin, p1, IM_COL32(18, 18, 24, 255), r);
    dl->AddRect(origin, p1, IM_COL32(58, 62, 82, 255), r, 0, 1.2f);

    // Subtle 3x3 breadboard dot grid
    for (int gy = 0; gy < 3; ++gy) {
        for (int gx = 0; gx < 3; ++gx) {
            const float x = origin.x + size * (0.24f + 0.26f * static_cast<float>(gx));
            const float y = origin.y + size * (0.24f + 0.26f * static_cast<float>(gy));
            dl->AddCircleFilled(ImVec2(x, y), std::max(1.0f, size * 0.035f), IM_COL32(62, 66, 88, 210), 8);
        }
    }

    // Glowing indigo clipped overdrive waveform
    const ImVec2 pts[7] = {
        {origin.x + size * 0.16f, origin.y + size * 0.50f},
        {origin.x + size * 0.28f, origin.y + size * 0.50f},
        {origin.x + size * 0.37f, origin.y + size * 0.28f},
        {origin.x + size * 0.48f, origin.y + size * 0.28f},
        {origin.x + size * 0.57f, origin.y + size * 0.72f},
        {origin.x + size * 0.68f, origin.y + size * 0.72f},
        {origin.x + size * 0.79f, origin.y + size * 0.50f},
    };
    dl->AddPolyline(pts, 7, IM_COL32(99, 102, 241, 90), ImDrawFlags_None, size * 0.15f);
    dl->AddPolyline(pts, 7, IM_COL32(129, 140, 248, 255), ImDrawFlags_None, std::max(1.8f, size * 0.08f));

    // Emerald studio LED indicator dot with subtle glow
    const ImVec2 led(origin.x + size * 0.80f, origin.y + size * 0.50f);
    dl->AddCircleFilled(led, size * 0.14f, IM_COL32(34, 197, 94, 70), 12);
    dl->AddCircleFilled(led, size * 0.085f, IM_COL32(34, 197, 94, 255), 12);
}

std::vector<std::filesystem::path> scan_builtin_circuit_presets(const std::filesystem::path& assets_dir) {
    std::vector<std::filesystem::path> presets;
    std::error_code ec;
    auto scan_dir = [&](const std::filesystem::path& dir) {
        if (std::filesystem::exists(dir, ec) && std::filesystem::is_directory(dir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const auto ext = entry.path().extension();
                if (ext == ".json" || ext == ".psim") {
                    presets.push_back(entry.path());
                }
            }
        }
    };
    scan_dir(assets_dir / L"circuits");
    scan_dir(assets_dir / L"circuits" / L"user");
    scan_dir(tonegrid::ui::get_user_presets_dir());
    std::sort(presets.begin(), presets.end(), [](const auto& a, const auto& b) {
        return a.stem().wstring() < b.stem().wstring();
    });
    return presets;
}

tonegrid::layout::LayoutNetlist circuit_to_layout_netlist(
    const tonegrid::dsp::spice::CircuitNetlist& src) {
    using namespace tonegrid::dsp::spice;
    tonegrid::layout::LayoutNetlist out;
    out.name = src.name;

    auto node_name = [&](NodeId id) -> std::string {
        return (id < src.nodes.size()) ? src.nodes[id].name : "0";
    };

    out.external_nets.push_back(node_name(src.input_node));
    out.external_nets.push_back(node_name(src.output_node));
    out.external_nets.push_back("0");
    if (const auto vcc = src.find_node("vcc"); vcc.has_value()) {
        out.external_nets.push_back(node_name(*vcc));
    }

    auto type_str = [](ComponentType t) -> std::string {
        switch (t) {
        case ComponentType::Resistor: return "R";
        case ComponentType::Capacitor: return "C";
        case ComponentType::Potentiometer: return "Pot";
        case ComponentType::Diode: return "Diode";
        case ComponentType::OpAmp: return "OpAmp";
        case ComponentType::Bjt: return "BJT";
        case ComponentType::Jfet: return "JFET";
        case ComponentType::Triode: return "Triode";
        }
        return "?";
    };

    for (const auto& c : src.components) {
        tonegrid::layout::LayoutComponentSpec spec;
        spec.id = c.id;
        spec.type = type_str(c.type);
        if (c.type == ComponentType::Diode) spec.value_label = c.diode.model;
        else if (c.type == ComponentType::OpAmp) spec.value_label = c.opamp.model;
        else if (c.type == ComponentType::Bjt) spec.value_label = c.bjt.model;
        else if (c.type == ComponentType::Jfet) spec.value_label = c.jfet.model;
        else if (c.type == ComponentType::Triode) spec.value_label = c.triode.model;
        else if (c.type == ComponentType::Potentiometer) {
            spec.value_label = tonegrid::ui::format_engineering_value("Pot", c.value);
        } else {
            spec.value_label = tonegrid::ui::format_engineering_value(spec.type, c.value);
        }
        for (const auto& p : c.pins) {
            spec.pins.push_back({p.pin_name, node_name(p.node)});
        }
        out.components.push_back(std::move(spec));
    }
    return out;
}

std::string format_time_mmss(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) seconds = 0.0;
    const int mins = static_cast<int>(seconds / 60.0);
    const double secs = seconds - static_cast<double>(mins) * 60.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%04.1f", mins, secs);
    return std::string(buf);
}

float dbfs_to_norm(float dbfs) {
    return std::clamp((dbfs + 60.0f) / 60.0f, 0.0f, 1.0f);
}

void draw_vu_meter(
    const char* label,
    const tonegrid::dsp::MeterSnapshot& meter,
    ImFont* mono_font,
    float width,
    float height) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%-6s", label);
    ImGui::SameLine();

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, height);
    ImGui::Dummy(size);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p_min = pos;
    const ImVec2 p_max(pos.x + size.x, pos.y + size.y);
    dl->AddRectFilled(p_min, p_max, IM_COL32(18, 18, 24, 255), 4.0f);

    const float rms_norm = dbfs_to_norm(meter.rms_dbfs);
    const float peak_norm = dbfs_to_norm(meter.peak_dbfs);
    constexpr int kSegments = 32;
    const float gap = 2.0f;
    const float seg_w = (size.x - 6.0f - gap * static_cast<float>(kSegments - 1)) /
                        static_cast<float>(kSegments);

    for (int i = 0; i < kSegments; ++i) {
        const float seg_frac = static_cast<float>(i + 1) / static_cast<float>(kSegments);
        const float x0 = p_min.x + 3.0f + static_cast<float>(i) * (seg_w + gap);
        const float x1 = x0 + seg_w;
        ImU32 lit_col = tonegrid::ui::colors::kLedGreen;
        ImU32 dim_col = IM_COL32(20, 44, 30, 255);
        if (seg_frac > 0.90f) {
            lit_col = tonegrid::ui::colors::kDanger;
            dim_col = IM_COL32(58, 22, 24, 255);
        } else if (seg_frac > 0.72f) {
            lit_col = tonegrid::ui::colors::kAmber;
            dim_col = IM_COL32(58, 46, 18, 255);
        }
        const bool rms_lit = (rms_norm >= seg_frac - (0.5f / static_cast<float>(kSegments)));
        const bool peak_lit = (peak_norm > 0.0f &&
                               std::abs(peak_norm - seg_frac) <= (1.0f / static_cast<float>(kSegments)));
        ImU32 col = rms_lit ? lit_col : (peak_lit ? IM_COL32(243, 244, 246, 255) : dim_col);
        dl->AddRectFilled(ImVec2(x0, p_min.y + 3.0f), ImVec2(x1, p_max.y - 3.0f), col, 1.5f);
    }
    dl->AddRect(p_min, p_max, tonegrid::ui::colors::kBorder, 4.0f);

    ImGui::SameLine();
    if (mono_font) ImGui::PushFont(mono_font);
    char db_buf[32];
    if (meter.peak_dbfs <= -95.5f) std::snprintf(db_buf, sizeof(db_buf), " -inf dB");
    else std::snprintf(db_buf, sizeof(db_buf), "%5.1f dB", meter.peak_dbfs);
    ImGui::TextUnformatted(db_buf);
    ImGui::SameLine();
    if (meter.clipped) ImGui::TextColored(ImVec4(0.94f, 0.27f, 0.27f, 1.0f), "CLIP");
    else ImGui::TextDisabled("OK");
    if (mono_font) ImGui::PopFont();

    ImGui::PopID();
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    tonegrid::ui::init_logging_and_crash_handler();
    tonegrid::ui::AppSettings app_settings{};
    (void)tonegrid::ui::load_app_settings(app_settings);

    // Core DSP & Audio I/O (untouched real-time audio path)
    tonegrid::dsp::Engine dsp_engine;
    dsp_engine.prepare({});
    dsp_engine.set_input_channel_mode(
        static_cast<tonegrid::dsp::InputChannelMode>(std::clamp(app_settings.input_channel_mode, 0, 2)));
    dsp_engine.set_input_gain_db(app_settings.input_gain_db);
    dsp_engine.set_output_gain_db(app_settings.output_gain_db);
    dsp_engine.noise_gate().set_enabled(app_settings.noise_gate_enabled);
    dsp_engine.noise_gate().set_threshold_db(app_settings.noise_gate_threshold_db);

    tonegrid::ui::AudioIO audio_io(dsp_engine);
    audio_io.initialize();
    tonegrid::ui::AssetLoader asset_loader;
    tonegrid::ui::AiCircuitDebugger ai_debugger;
    tonegrid::ui::ImageSchematicImporter image_importer;
    bool open_ai_settings_modal = false;
    bool open_new_preset_modal = false;
    bool open_save_preset_modal = false;
    bool open_unsaved_exit_modal = false;
    bool open_about_modal = false;
    bool project_dirty = false;
    char preset_modal_name_buf[128] = "My Custom Pedal";
    char preset_modal_author_buf[128] = "ToneGrid User";
    strncpy_s(preset_modal_author_buf, sizeof(preset_modal_author_buf), app_settings.default_author.c_str(), _TRUNCATE);
    float preset_modal_supply_v = 9.0f;

    int selected_capture = audio_io.default_capture_index();
    int selected_playback = audio_io.default_playback_index();
    if (!app_settings.capture_device_name.empty()) {
        const auto& caps = audio_io.capture_devices();
        for (std::size_t i = 0; i < caps.size(); ++i) {
            if (caps[i].name == app_settings.capture_device_name) {
                selected_capture = static_cast<int>(i);
                break;
            }
        }
    }
    if (!app_settings.playback_device_name.empty()) {
        const auto& pbs = audio_io.playback_devices();
        for (std::size_t i = 0; i < pbs.size(); ++i) {
            if (pbs[i].name == app_settings.playback_device_name) {
                selected_playback = static_cast<int>(i);
                break;
            }
        }
    }
    constexpr std::array<std::uint32_t, 4> kBufferOptions = {64, 128, 256, 512};
    int selected_buffer_idx = std::clamp(app_settings.buffer_size_index, 0, 3);
    bool exclusive_mode = app_settings.exclusive_mode;

    std::string loaded_wav_name;
    std::string di_load_error;
    std::string loaded_ref_name;
    std::string ref_load_error;
    std::string loaded_spice_name;
    std::string loaded_spice_raw_json;
    std::string spice_load_error;
    std::string loaded_nam_name;
    std::string nam_load_error;
    std::string loaded_ir_name;
    std::string ir_load_error;

    const std::filesystem::path resolved_assets_dir = resolve_assets_dir();
    const std::string resolved_assets_utf8 = wide_to_utf8(resolved_assets_dir.wstring());
    auto builtin_presets = scan_builtin_circuit_presets(resolved_assets_dir);
    int selected_preset_idx = -1;
    int selected_di_preset_idx = -1;
    int selected_builtin_ir_idx = -1;
    bool tuner_enabled = true;

    // UI Workspace & Cirkit Shell State (start directly in Schematic Design view so circuits are visible immediately!)
    WorkspaceMode active_mode = WorkspaceMode::Design;
    char search_parts_buf[128] = "";
    tonegrid::ui::PartCategory selected_category = tonegrid::ui::PartCategory::All;
    tonegrid::ui::CanvasViewport canvas_viewport{};
    tonegrid::ui::SchematicViewport schematic_viewport{};
    tonegrid::ui::V2LabState v2_lab_state{};
    schematic_viewport.paper_mode = app_settings.paper_mode;
    tonegrid::layout::StripboardStyle stripboard_style =
        (app_settings.stripboard_style == 2) ? tonegrid::layout::StripboardStyle::Pedal1590BB
                                             : tonegrid::layout::StripboardStyle::Pedal1590B;
    std::string status_toast;

    // Active .psim Project + Board + Auto-Router candidates + BOM
    tonegrid::layout::PsimProject active_project;
    std::vector<std::string> project_warnings;
    {
        const auto sample = tonegrid::ui::make_sample_layout_netlist();
        active_project.meta.name = sample.name;
        active_project.meta.author = "ToneGrid Studio";
        active_project.meta.date = "2026-12-21";
        for (const auto& sc : sample.components) {
            tonegrid::layout::PsimComponent pc;
            pc.id = sc.id;
            pc.type = sc.type;
            pc.label = sc.id;
            pc.value = sc.value_label;
            pc.model = (sc.type == "Diode" || sc.type == "OpAmp" || sc.type == "BJT" || sc.type == "JFET")
                           ? sc.value_label
                           : "";
            pc.footprint = tonegrid::layout::infer_default_footprint(sc.type, sc.value_label);
            pc.pins = sc.pins;
            active_project.components.push_back(std::move(pc));
        }
        tonegrid::layout::rebuild_psim_nets(active_project);
    }

    tonegrid::layout::LayoutNetlist active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
    tonegrid::layout::BoardType router_board_type = tonegrid::layout::BoardType::Breadboard;
    std::vector<tonegrid::layout::LayoutCandidate> layout_candidates =
        tonegrid::layout::auto_route_netlist(
            active_layout_netlist,
            tonegrid::layout::AutoRouteOptions{.board_type = router_board_type, .max_candidates = 3});
    int selected_candidate_idx = 0;
    tonegrid::layout::Board active_board =
        !layout_candidates.empty() ? layout_candidates[0].board
                                   : tonegrid::layout::Board::create_breadboard(30);
    tonegrid::layout::ValidationResult active_validation =
        !layout_candidates.empty() ? layout_candidates[0].validation
                                   : tonegrid::layout::validate_layout(active_board, active_layout_netlist);
    tonegrid::layout::sync_board_into_psim(active_project, active_board);
    std::vector<tonegrid::ui::BomEntry> active_bom =
        tonegrid::ui::build_bom_from_netlist(active_layout_netlist);

    // Editable Properties panel buffers
    std::string prop_synced_id;
    char prop_label_buf[64] = "";
    char prop_value_buf[64] = "";
    char meta_name_buf[128] = "";
    char meta_author_buf[128] = "";
    strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
    strncpy_s(meta_author_buf, sizeof(meta_author_buf), active_project.meta.author.c_str(), _TRUNCATE);

    // Multi-pedal SPICE chain state (up to 4 serial circuits before NAM -> IR -> Noise Gate)
    std::size_t active_chain_slot = 0;
    std::array<std::string, tonegrid::dsp::Engine::kMaxSpiceSlots> slot_raw_jsons{};

    auto get_active_sample_rate = [&]() -> double {
        const auto st = audio_io.status();
        return (st.sample_rate > 0) ? static_cast<double>(st.sample_rate) : dsp_engine.config().sample_rate;
    };

    auto trigger_live_dsp_rebuild = [&]() {
        const std::string spice_json = tonegrid::layout::psim_to_spice_json(active_project);
        loaded_spice_raw_json = spice_json;
        slot_raw_jsons[active_chain_slot] = spice_json;
        asset_loader.request_spice_json(
            spice_json,
            active_project.meta.name,
            get_active_sample_rate(),
            /*keep_existing_layout=*/true,
            active_chain_slot);
    };

    auto load_slot_from_file = [&](std::size_t slot_idx, const std::filesystem::path& fpath) {
        std::ifstream ifs(fpath, std::ios::in | std::ios::binary);
        if (!ifs.is_open()) {
            status_toast = "Could not open circuit file.";
            return;
        }
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        tonegrid::layout::PsimProject parsed;
        std::string err;
        if (!tonegrid::layout::deserialize_psim_json(content, parsed, err)) {
            status_toast = "Slot load error: " + err;
            return;
        }
        const std::string spice_json = tonegrid::layout::psim_to_spice_json(parsed);
        slot_raw_jsons[slot_idx] = spice_json;
        dsp_engine.set_spice_slot_bypass(slot_idx, false);
        asset_loader.request_spice_json(
            spice_json,
            parsed.meta.name.empty() ? wide_to_utf8(fpath.stem().wstring()) : parsed.meta.name,
            get_active_sample_rate(),
            /*keep_existing_layout=*/true,
            slot_idx);
        status_toast = "Loaded into Slot " + std::to_string(slot_idx + 1) + ": " + parsed.meta.name;
    };

    auto regenerate_board = [&](tonegrid::layout::BoardType btype) {
        router_board_type = btype;
        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
        layout_candidates = tonegrid::layout::auto_route_netlist(
            active_layout_netlist,
            tonegrid::layout::AutoRouteOptions{
                .board_type = btype,
                .stripboard_style = (btype == tonegrid::layout::BoardType::Stripboard)
                                        ? stripboard_style
                                        : tonegrid::layout::StripboardStyle::Auto,
                .max_candidates = 3,
                .sa_iterations = 1200,
                .seed = 1337,
            });
        selected_candidate_idx = 0;
        if (!layout_candidates.empty()) {
            active_board = layout_candidates[0].board;
            active_validation = layout_candidates[0].validation;
        } else {
            active_board = (btype == tonegrid::layout::BoardType::Breadboard)
                               ? tonegrid::layout::Board::create_breadboard(30)
                               : tonegrid::layout::Board::create_stripboard(36, 14);
            active_validation = tonegrid::layout::validate_layout(active_board, active_layout_netlist);
        }
        tonegrid::layout::sync_board_into_psim(active_project, active_board);
        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
    };

    auto load_project_json_text = [&](const std::string& raw_text, const std::string& display_name, bool prefer_saved_layout) {
        tonegrid::layout::PsimProject parsed;
        std::string err;
        std::vector<std::string> warnings;
        if (!tonegrid::layout::deserialize_psim_json(raw_text, parsed, err, &warnings)) {
            spice_load_error = err;
            status_toast = "Load failed: " + err;
            return false;
        }
        active_project = std::move(parsed);
        project_warnings = std::move(warnings);
        strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
        strncpy_s(meta_author_buf, sizeof(meta_author_buf), active_project.meta.author.c_str(), _TRUNCATE);
        canvas_viewport.selected_component_id.clear();
        schematic_viewport.selected_component_id.clear();
        prop_synced_id.clear();
        tonegrid::ui::auto_arrange_schematic(active_project, schematic_viewport);

        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);

        if (prefer_saved_layout && active_project.layout.has_layout) {
            if (auto restored = tonegrid::layout::psim_to_board(active_project); restored.has_value()) {
                active_board = std::move(*restored);
                router_board_type = active_board.type();
                if (active_mode == WorkspaceMode::Breadboard || active_mode == WorkspaceMode::Stripboard) {
                    active_mode = (router_board_type == tonegrid::layout::BoardType::Breadboard)
                                      ? WorkspaceMode::Breadboard
                                      : WorkspaceMode::Stripboard;
                }
                active_validation = tonegrid::layout::validate_layout(active_board, active_layout_netlist);
                layout_candidates.clear();
                layout_candidates.push_back(tonegrid::layout::LayoutCandidate{
                    .variant_label = "Saved Layout (.psim)",
                    .board = active_board,
                    .validation = active_validation,
                    .metrics = {},
                });
                selected_candidate_idx = 0;
            } else {
                regenerate_board(router_board_type);
            }
        } else {
            regenerate_board(router_board_type);
        }

        loaded_spice_name = display_name;
        project_dirty = false;
        trigger_live_dsp_rebuild();
        status_toast = "Loaded " + display_name;
        return true;
    };

    auto save_autosave_snapshot = [&]() {
        try {
            tonegrid::layout::sync_board_into_psim(active_project, active_board);
            std::ofstream ofs(tonegrid::ui::get_autosave_recovery_path(), std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs << tonegrid::layout::serialize_psim_json(active_project);
            }
        } catch (...) {
        }
    };

    auto clear_autosave_snapshot = []() {
        std::error_code ec;
        std::filesystem::remove(tonegrid::ui::get_autosave_recovery_path(), ec);
    };

    // Arrange initial schematic and preload initial sample circuit into DSP engine
    tonegrid::ui::auto_arrange_schematic(active_project, schematic_viewport);
    trigger_live_dsp_rebuild();

    // Global Undo / Redo snapshot history (Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z)
    struct EditorSnapshot {
        tonegrid::layout::PsimProject project;
        tonegrid::layout::Board board;
        std::unordered_map<std::string, tonegrid::ui::SchematicPlacement> schematic_placements;
    };
    constexpr std::size_t kMaxUndoDepth = 64;
    std::vector<EditorSnapshot> undo_stack;
    std::vector<EditorSnapshot> redo_stack;
    bool board_drag_undo_pushed = false;

    auto push_undo_snapshot = [&]() {
        if (undo_stack.size() >= kMaxUndoDepth) {
            undo_stack.erase(undo_stack.begin());
        }
        undo_stack.push_back(EditorSnapshot{
            .project = active_project,
            .board = active_board,
            .schematic_placements = schematic_viewport.placements,
        });
        redo_stack.clear();
        project_dirty = true;
        save_autosave_snapshot();
    };

    auto apply_editor_snapshot = [&](EditorSnapshot&& snap) {
        active_project = std::move(snap.project);
        active_board = std::move(snap.board);
        router_board_type = active_board.type();
        schematic_viewport.placements = std::move(snap.schematic_placements);
        schematic_viewport.selected_ids.clear();
        schematic_viewport.selected_component_id.clear();
        canvas_viewport.selected_component_id.clear();
        prop_synced_id.clear();
        strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
        strncpy_s(meta_author_buf, sizeof(meta_author_buf), active_project.meta.author.c_str(), _TRUNCATE);
        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
        active_validation = tonegrid::layout::validate_layout(active_board, active_layout_netlist);
        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
        trigger_live_dsp_rebuild();
    };

    auto perform_undo = [&]() {
        if (undo_stack.empty()) {
            status_toast = "Nothing to undo";
            return;
        }
        redo_stack.push_back(EditorSnapshot{
            .project = active_project,
            .board = active_board,
            .schematic_placements = schematic_viewport.placements,
        });
        EditorSnapshot prev = std::move(undo_stack.back());
        undo_stack.pop_back();
        apply_editor_snapshot(std::move(prev));
        status_toast = "Undo (" + std::to_string(undo_stack.size()) + " steps left)";
    };

    auto perform_redo = [&]() {
        if (redo_stack.empty()) {
            status_toast = "Nothing to redo";
            return;
        }
        undo_stack.push_back(EditorSnapshot{
            .project = active_project,
            .board = active_board,
            .schematic_placements = schematic_viewport.placements,
        });
        EditorSnapshot next = std::move(redo_stack.back());
        redo_stack.pop_back();
        apply_editor_snapshot(std::move(next));
        status_toast = "Redo (" + std::to_string(redo_stack.size()) + " left)";
    };

    // Spectrum & AI Debugger state
    tonegrid::dsp::SpectrumAnalyzer::SpectrumSnapshot spectrum_snapshot{};
    std::string ai_analysis_output =
        "Load a SPICE circuit + DI + Reference (or click 'Gen Ref') and click 'Analyze Circuit & Tone'.";
    char llm_endpoint_buf[256] =
        "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent";
    char llm_model_buf[128] = "gemini-2.5-flash";
    char llm_key_buf[256] = "";
    strncpy_s(llm_endpoint_buf, sizeof(llm_endpoint_buf), app_settings.llm_endpoint.c_str(), _TRUNCATE);
    strncpy_s(llm_model_buf, sizeof(llm_model_buf), app_settings.llm_model.c_str(), _TRUNCATE);
    if (!app_settings.llm_api_key.empty()) {
        strncpy_s(llm_key_buf, sizeof(llm_key_buf), app_settings.llm_api_key.c_str(), _TRUNCATE);
    } else {
        char* env_val = nullptr;
        std::size_t env_len = 0;
        if (_dupenv_s(&env_val, &env_len, "GEMINI_API_KEY") == 0 && env_val != nullptr) {
            strncpy_s(llm_key_buf, sizeof(llm_key_buf), env_val, _TRUNCATE);
            std::free(env_val);
        }
    }

    ImGui_ImplWin32_EnableDpiAwareness();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_TONEGRID_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(IDI_TONEGRID_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.lpszClassName = L"ToneGridWindowClass";
    if (!RegisterClassExW(&wc)) return 1;

    int init_x = CW_USEDEFAULT;
    int init_y = CW_USEDEFAULT;
    const int init_w = std::clamp(app_settings.window_w, 1024, 7680);
    const int init_h = std::clamp(app_settings.window_h, 640, 4320);
    if (app_settings.window_x >= GetSystemMetrics(SM_XVIRTUALSCREEN) &&
        app_settings.window_y >= GetSystemMetrics(SM_YVIRTUALSCREEN)) {
        init_x = app_settings.window_x;
        init_y = app_settings.window_y;
    }

    const std::wstring win_title = wide_to_utf8(L"").empty()
        ? (L"ToneGrid Studio v" + [&]() {
              const std::string vs = TONEGRID_VERSION_STRING;
              return std::wstring(vs.begin(), vs.end());
          }())
        : L"ToneGrid Studio";
    HWND hwnd = CreateWindowW(
        wc.lpszClassName, win_title.c_str(), WS_OVERLAPPEDWINDOW,
        init_x, init_y, init_w, init_h, nullptr, nullptr, wc.hInstance, nullptr);
    if (hwnd == nullptr) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }
    DragAcceptFiles(hwnd, TRUE);
    {
        const UINT dpi = GetDpiForWindow(hwnd);
        if (dpi > 0) {
            g_dpiScale = std::clamp(static_cast<float>(dpi) / 96.0f, 0.75f, 3.5f);
        }
    }
    if (wc.hIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(wc.hIcon));
    if (wc.hIconSm) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(wc.hIconSm));
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        if (auto fn = reinterpret_cast<DwmSetAttrFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
            const BOOL dark = TRUE;
            fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
            const DWORD round_pref = 2; // DWMWCP_ROUND
            fn(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round_pref, sizeof(round_pref));
            const COLORREF border_col = RGB(0x2A, 0x2A, 0x33);
            fn(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border_col, sizeof(border_col));
            const COLORREF cap_col = RGB(0x12, 0x12, 0x16);
            fn(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap_col, sizeof(cap_col));
        }
        struct DwmMargins { int left, right, top, bottom; };
        using DwmExtendFn = HRESULT(WINAPI*)(HWND, const DwmMargins*);
        if (auto ext = reinterpret_cast<DwmExtendFn>(GetProcAddress(dwm, "DwmExtendFrameIntoClientArea"))) {
            const DwmMargins m{0, 0, 1, 0};
            ext(hwnd, &m);
        }
        FreeLibrary(dwm);
    }
    SetWindowPos(
        hwnd, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    if (!create_device_d3d(hwnd)) {
        cleanup_device_d3d();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ShowWindow(hwnd, app_settings.window_maximized ? SW_SHOWMAXIMIZED : nCmdShow);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const std::string imgui_ini_utf8 = wide_to_utf8(tonegrid::ui::get_imgui_ini_path().wstring());
    io.IniFilename = imgui_ini_utf8.c_str();

    tonegrid::ui::ThemeFonts fonts =
        tonegrid::ui::load_tone3000_fonts(io, resolved_assets_utf8.c_str(), g_dpiScale);
    tonegrid::ui::load_ic_database(resolved_assets_utf8.c_str());
    tonegrid::ui::apply_tone3000_theme(g_dpiScale);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    constexpr float clear_color[4] = {11.0f / 255.0f, 11.0f / 255.0f, 13.0f / 255.0f, 1.0f};

    bool done = false;
    while (!done) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (g_swapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            Sleep(10);
            continue;
        }
        g_swapChainOccluded = false;

        if (g_resizeWidth != 0 && g_resizeHeight != 0) {
            cleanup_render_target();
            g_pSwapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeWidth = 0;
            g_resizeHeight = 0;
            create_render_target();
        }

        // Dynamic Per-Monitor v2 HiDPI font & style rebuild on WM_DPICHANGED
        if (g_pendingDpiScale > 0.0f) {
            const float next_scale = std::clamp(g_pendingDpiScale, 0.75f, 3.5f);
            g_pendingDpiScale = 0.0f;
            if (std::fabs(next_scale - g_dpiScale) > 0.01f) {
                g_dpiScale = next_scale;
                ImGui_ImplDX11_InvalidateDeviceObjects();
                io.Fonts->Clear();
                fonts = tonegrid::ui::load_tone3000_fonts(io, resolved_assets_utf8.c_str(), g_dpiScale);
                io.Fonts->Build();
                ImGui_ImplDX11_CreateDeviceObjects();
                tonegrid::ui::apply_tone3000_theme(g_dpiScale);
            }
        }

        // Handle OS Drag & Drop files (.psim, .json, .nam, .wav)
        if (!g_droppedFiles.empty()) {
            auto dropped = std::move(g_droppedFiles);
            g_droppedFiles.clear();
            for (const auto& wpath : dropped) {
                const std::filesystem::path fp(wpath);
                std::string ext = wide_to_utf8(fp.extension().wstring());
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                const std::string fname = wide_to_utf8(fp.filename().wstring());

                if (ext == ".psim" || ext == ".json") {
                    std::ifstream ifs(fp, std::ios::in | std::ios::binary);
                    if (ifs.is_open()) {
                        std::string content(
                            (std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                        push_undo_snapshot();
                        if (load_project_json_text(content, fname, true)) {
                            tonegrid::ui::push_recent_project(app_settings, wide_to_utf8(fp.wstring()));
                            tonegrid::ui::log_info("Drag-dropped circuit loaded: " + fname);
                        }
                    }
                } else if (ext == ".nam") {
                    asset_loader.request_nam_model(wpath, fname, get_active_sample_rate());
                    app_settings.last_nam_path = wide_to_utf8(fp.wstring());
                    status_toast = "Loading dropped NAM model: " + fname;
                } else if (ext == ".wav") {
                    std::string low_name = fname;
                    for (char& ch : low_name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    std::error_code ec;
                    const auto fsz = std::filesystem::file_size(fp, ec);
                    const bool looks_like_ir =
                        (!ec && fsz > 0 && fsz < 320 * 1024) ||
                        low_name.find("ir") != std::string::npos ||
                        low_name.find("cab") != std::string::npos ||
                        low_name.find("4x12") != std::string::npos ||
                        low_name.find("2x12") != std::string::npos ||
                        low_name.find("1x12") != std::string::npos;
                    if (looks_like_ir) {
                        asset_loader.request_ir_wav(wpath, fname, get_active_sample_rate());
                        app_settings.last_ir_path = wide_to_utf8(fp.wstring());
                        status_toast = "Loading dropped Cabinet IR: " + fname;
                    } else {
                        selected_di_preset_idx = -1;
                        asset_loader.request_di_wav(wpath, fname);
                        app_settings.last_di_path = wide_to_utf8(fp.wstring());
                        status_toast = "Loading dropped DI WAV: " + fname;
                    }
                } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp") {
                    if (llm_key_buf[0] == '\0') {
                        open_ai_settings_modal = true;
                        status_toast = "Set Vision LLM API key to import dropped schematic image.";
                    } else if (!image_importer.is_busy()) {
                        image_importer.start_import(fp, llm_endpoint_buf, llm_model_buf, llm_key_buf);
                        status_toast = "AI importing dropped schematic image: " + fname;
                    }
                } else {
                    status_toast = "Unsupported dropped file type: " + fname;
                }
            }
        }

        if (IsWindow(hwnd)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(hwnd, &wp)) {
                app_settings.window_maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                app_settings.window_x = wp.rcNormalPosition.left;
                app_settings.window_y = wp.rcNormalPosition.top;
                app_settings.window_w = std::max<int>(1024, wp.rcNormalPosition.right - wp.rcNormalPosition.left);
                app_settings.window_h = std::max<int>(640, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
            }
        }

        // Intercept window close request when schematic has unsaved changes
        if (g_closeRequested) {
            g_closeRequested = false;
            if (!project_dirty) {
                g_allowImmediateDestroy = true;
                DestroyWindow(hwnd);
                continue;
            }
            open_unsaved_exit_modal = true;
        }

        // Lock-free retired memory reclamation & background asset polling
        dsp_engine.di_player().reclaim_retired();
        for (std::size_t s = 0; s < tonegrid::dsp::Engine::kMaxSpiceSlots; ++s) {
            dsp_engine.spice_slot(s).reclaim_retired();
        }
        dsp_engine.nam_processor().reclaim_retired();
        dsp_engine.ir_convolver().reclaim_retired();
        if (dsp_engine.wav_recorder().is_recording()) {
            dsp_engine.wav_recorder().drain_to_storage();
        }

        // USB Audio Interface Hot-Plug Detection (WM_DEVICECHANGE with 250ms debounce + graceful disconnect)
        if (g_audioDevicesChanged && (GetTickCount64() - g_audioDevicesChangedTick) >= 250ULL) {
            g_audioDevicesChanged = false;
            const bool was_running = audio_io.status().running;
            std::string prev_cap;
            std::string prev_pb;
            if (selected_capture >= 0 &&
                static_cast<std::size_t>(selected_capture) < audio_io.capture_devices().size()) {
                prev_cap = audio_io.capture_devices()[static_cast<std::size_t>(selected_capture)].name;
            }
            if (selected_playback >= 0 &&
                static_cast<std::size_t>(selected_playback) < audio_io.playback_devices().size()) {
                prev_pb = audio_io.playback_devices()[static_cast<std::size_t>(selected_playback)].name;
            }
            if (audio_io.refresh_devices()) {
                bool cap_found = false;
                bool pb_found = false;
                selected_capture = audio_io.default_capture_index();
                selected_playback = audio_io.default_playback_index();
                const auto& caps = audio_io.capture_devices();
                for (std::size_t i = 0; i < caps.size(); ++i) {
                    if (caps[i].name == prev_cap) {
                        selected_capture = static_cast<int>(i);
                        cap_found = true;
                        break;
                    }
                }
                const auto& pbs = audio_io.playback_devices();
                for (std::size_t i = 0; i < pbs.size(); ++i) {
                    if (pbs[i].name == prev_pb) {
                        selected_playback = static_cast<int>(i);
                        pb_found = true;
                        break;
                    }
                }
                if (was_running && (!cap_found || !pb_found)) {
                    audio_io.stop();
                    const bool reopened = audio_io.start_duplex(
                        selected_capture, selected_playback,
                        kBufferOptions[static_cast<std::size_t>(selected_buffer_idx)],
                        exclusive_mode);
                    status_toast = reopened
                                       ? "USB audio device unplugged — switched to default device"
                                       : "USB audio device unplugged — stream stopped cleanly";
                    tonegrid::ui::log_warn(status_toast);
                } else {
                    tonegrid::ui::log_info("Audio device list refreshed after WM_DEVICECHANGE.");
                    status_toast = "Audio devices updated (hot-plug)";
                }
            }
        }

        if (auto di_res = asset_loader.take_di_result(); di_res.has_value()) {
            if (di_res->ok && di_res->clip) {
                dsp_engine.di_player().load_clip(std::move(di_res->clip));
                dsp_engine.set_signal_source(tonegrid::dsp::SignalSource::DiFile);
                loaded_wav_name = std::move(di_res->display_name);
                di_load_error.clear();
            } else {
                di_load_error = std::move(di_res->error);
            }
        }
        if (auto ref_res = asset_loader.take_ref_result(); ref_res.has_value()) {
            if (ref_res->ok && ref_res->clip) {
                dsp_engine.di_player().load_reference_clip(std::move(ref_res->clip));
                loaded_ref_name = std::move(ref_res->display_name);
                ref_load_error.clear();
            } else {
                ref_load_error = std::move(ref_res->error);
            }
        }
        while (auto spice_res = asset_loader.take_spice_result()) {
            const std::size_t sidx = std::min(spice_res->slot_index, tonegrid::dsp::Engine::kMaxSpiceSlots - 1);
            if (spice_res->ok && spice_res->circuit.valid()) {
                dsp_engine.spice_slot(sidx).install_prepared(std::move(spice_res->circuit));
                slot_raw_jsons[sidx] = spice_res->raw_json;

                // Auto-attenuate output Level/Volume/Master pots when chaining 2+ SPICE pedals
                // so the downstream pedal isn't slammed into harsh rail clipping.
                std::size_t loaded_slots = 0;
                for (std::size_t k = 0; k < tonegrid::dsp::Engine::kMaxSpiceSlots; ++k) {
                    if (dsp_engine.spice_slot(k).info().loaded) {
                        ++loaded_slots;
                    }
                }
                if (loaded_slots >= 2) {
                    auto cap_level_pots = [&](std::size_t slot_i, float max_pos) {
                        const auto info = dsp_engine.spice_slot(slot_i).info();
                        if (!info.loaded) return;
                        for (std::size_t p = 0; p < info.pots.size(); ++p) {
                            std::string lbl = info.pots[p].label;
                            for (char& ch : lbl) {
                                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                            }
                            if (lbl.find("level") != std::string::npos ||
                                lbl.find("vol") != std::string::npos ||
                                lbl.find("out") != std::string::npos ||
                                lbl.find("master") != std::string::npos) {
                                const float cur = dsp_engine.spice_slot(slot_i).pot_position(p);
                                if (cur > max_pos) {
                                    dsp_engine.spice_slot(slot_i).set_pot_position(p, max_pos);
                                }
                            }
                        }
                    };
                    // Lower preceding pedal(s) feeding into the next stage, and keep newly chained stage moderate.
                    for (std::size_t k = 0; k < sidx; ++k) {
                        cap_level_pots(k, 0.25f);
                    }
                    if (sidx > 0) {
                        cap_level_pots(sidx, 0.35f);
                    }
                }

                if (sidx == active_chain_slot) {
                    loaded_spice_name = std::move(spice_res->display_name);
                    loaded_spice_raw_json = std::move(spice_res->raw_json);
                    if (!spice_res->keep_existing_layout) {
                        active_layout_netlist = circuit_to_layout_netlist(dsp_engine.spice_slot(sidx).netlist());
                        regenerate_board(router_board_type);
                    }
                }
                spice_load_error.clear();
            } else {
                spice_load_error = std::move(spice_res->error);
            }
        }
        if (auto nam_res = asset_loader.take_nam_result(); nam_res.has_value()) {
            if (nam_res->ok && nam_res->model.valid()) {
                dsp_engine.nam_processor().install_prepared(std::move(nam_res->model));
                loaded_nam_name = std::move(nam_res->display_name);
                nam_load_error.clear();
            } else {
                nam_load_error = std::move(nam_res->error);
            }
        }
        if (auto ir_res = asset_loader.take_ir_result(); ir_res.has_value()) {
            if (ir_res->ok && ir_res->ir.valid()) {
                dsp_engine.ir_convolver().install_prepared(std::move(ir_res->ir));
                loaded_ir_name = std::move(ir_res->display_name);
                ir_load_error.clear();
            } else {
                ir_load_error = std::move(ir_res->error);
            }
        }
        if (auto ai_res = ai_debugger.take_result(); ai_res.has_value()) {
            ai_analysis_output = std::move(ai_res->analysis_text);
        }
        if (auto img_res = image_importer.take_result(); img_res.has_value()) {
            if (img_res->ok) {
                selected_preset_idx = -1;
                if (load_project_json_text(img_res->psim_json, "AI: " + img_res->source_filename, false)) {
                    for (const auto& w : img_res->warnings) {
                        project_warnings.push_back(w);
                    }
                    status_toast = "AI imported " + img_res->source_filename +
                                   (project_warnings.empty() ? " (0 warnings)" : " (check Warnings)");
                }
            } else {
                project_warnings.clear();
                project_warnings.push_back("AI Image Import: " + img_res->error);
                status_toast = "AI Import failed: " + img_res->error;
            }
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        // Global Ctrl+Z (Undo) and Ctrl+Y / Ctrl+Shift+Z (Redo) hotkeys
        if (!io.WantTextInput && io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_Z)) {
                if (io.KeyShift) perform_redo();
                else perform_undo();
            } else if (ImGui::IsKeyPressed(ImGuiKey_Y)) {
                perform_redo();
            }
        }

        const auto status = audio_io.status();
        const auto spice_info = dsp_engine.spice_processor().info();
        const auto nam_info = dsp_engine.nam_processor().info();
        const auto ir_info = dsp_engine.ir_convolver().info();

        // Full-viewport Antigravity / TONE3000 Studio Shell (seamless custom title bar)
        g_topbar_interactive_rects.clear();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

        constexpr ImGuiWindowFlags kHostFlags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

        if (ImGui::Begin("##ToneGridRoot", nullptr, kHostFlags)) {
            // =====================================================================
            // SEAMLESS CUSTOM TITLE BAR & STUDIO HEADER (48px, Antigravity style)
            // =====================================================================
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.071f, 0.071f, 0.086f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 0.0f));
            const int titlebar_px = current_titlebar_height_px();
            ImGui::BeginChild(
                "##TopBar",
                ImVec2(0.0f, static_cast<float>(titlebar_px)),
                ImGuiChildFlags_None,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            {
                ImDrawList* tdl = ImGui::GetWindowDrawList();
                const ImVec2 tb_pos = ImGui::GetWindowPos();
                const ImVec2 tb_sz = ImGui::GetWindowSize();
                // Crisp 1px bottom hairline separating header from workspace
                tdl->AddLine(
                    ImVec2(tb_pos.x, tb_pos.y + tb_sz.y - 1.0f),
                    ImVec2(tb_pos.x + tb_sz.x, tb_pos.y + tb_sz.y - 1.0f),
                    tonegrid::ui::colors::kBorder,
                    1.0f);

                ImGui::SetCursorPos(ImVec2(12.0f * g_dpiScale, 9.0f * g_dpiScale));

                // ToneGrid vector brand logo & active project title (with '*' dirty marker)
                const ImVec2 lp = ImGui::GetCursorScreenPos();
                draw_tonegrid_logo_badge(tdl, lp, 30.0f * g_dpiScale);
                if (ImGui::InvisibleButton("##about_logo_btn", ImVec2(30.0f * g_dpiScale, 30.0f * g_dpiScale))) {
                    open_about_modal = true;
                }
                record_topbar_item();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("About ToneGrid Studio v" TONEGRID_VERSION_STRING);
                }
                ImGui::SameLine(0.0f, 10.0f * g_dpiScale);

                ImGui::SetCursorPosY(10.0f * g_dpiScale);
                ImGui::PushFont(fonts.semibold);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("ToneGrid");
                ImGui::PopFont();
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("|");
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("%s%s",
                    active_layout_netlist.name.empty() ? "Untitled Pedal" : active_layout_netlist.name.c_str(),
                    project_dirty ? " *" : "");

                // Center-left segmented mode switcher: [Design] [Breadboard] [Stripboard] [Simulate]
                ImGui::SameLine(0.0f, 20.0f);
                ImGui::SetCursorPosY(10.0f);
                auto mode_button = [&](const char* lbl, WorkspaceMode m) {
                    const bool active = (active_mode == m);
                    if (active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.471f, 0.482f, 1.0f, 1.0f));
                    }
                    if (ImGui::Button(lbl, ImVec2(0.0f, 28.0f))) {
                        active_mode = m;
                        if (m == WorkspaceMode::Breadboard && router_board_type != tonegrid::layout::BoardType::Breadboard) {
                            regenerate_board(tonegrid::layout::BoardType::Breadboard);
                        } else if (m == WorkspaceMode::Stripboard && router_board_type != tonegrid::layout::BoardType::Stripboard) {
                            regenerate_board(tonegrid::layout::BoardType::Stripboard);
                        }
                    }
                    record_topbar_item();
                    if (active) ImGui::PopStyleColor(2);
                };

                mode_button("Design", WorkspaceMode::Design);
                ImGui::SameLine(0.0f, 4.0f);
                mode_button("Breadboard", WorkspaceMode::Breadboard);
                ImGui::SameLine(0.0f, 4.0f);
                mode_button("Stripboard", WorkspaceMode::Stripboard);
                ImGui::SameLine(0.0f, 4.0f);
                mode_button("Simulate", WorkspaceMode::Simulate);
                ImGui::SameLine(0.0f, 4.0f);
                mode_button("Lab", WorkspaceMode::Lab);

                // Right-aligned studio controls + native-style window controls (-, [], x)
                constexpr float kWinBtnsW = 132.0f; // 3 x 44px
                constexpr float kStudioRightW = 668.0f;
                const float cur_x = ImGui::GetCursorPosX();
                const float target_x = tb_sz.x - kWinBtnsW - kStudioRightW - 8.0f;
                if (target_x > cur_x + 12.0f) {
                    ImGui::SameLine(target_x);
                } else {
                    ImGui::SameLine(0.0f, 12.0f);
                }
                ImGui::SetCursorPosY(10.0f);

                // Active Audio / Bypass LED dot
                const ImVec2 led_pos = ImGui::GetCursorScreenPos();
                const bool pedal_active = status.running && !dsp_engine.spice_bypass();
                const ImU32 led_col = pedal_active
                                          ? tonegrid::ui::colors::kLedGreen
                                          : (status.running ? tonegrid::ui::colors::kAmber : IM_COL32(72, 74, 86, 255));
                tdl->AddCircleFilled(ImVec2(led_pos.x + 6.0f, led_pos.y + 14.0f), 4.5f, led_col, 14);
                ImGui::Dummy(ImVec2(14.0f, 28.0f));
                ImGui::SameLine(0.0f, 6.0f);

                if (!status.running) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.133f, 0.773f, 0.369f, 0.90f));
                    if (ImGui::Button("Play", ImVec2(58.0f, 28.0f))) {
                        audio_io.start_duplex(
                            selected_capture, selected_playback,
                            kBufferOptions[static_cast<std::size_t>(selected_buffer_idx)],
                            exclusive_mode);
                    }
                    record_topbar_item();
                    ImGui::PopStyleColor();
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.24f, 0.24f, 0.90f));
                    if (ImGui::Button("Stop", ImVec2(58.0f, 28.0f))) {
                        audio_io.stop();
                    }
                    record_topbar_item();
                    ImGui::PopStyleColor();
                }

                ImGui::SameLine(0.0f, 5.0f);
                const bool sp_byp = dsp_engine.spice_bypass();
                if (!sp_byp) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.38f, 0.26f, 1.0f));
                }
                if (ImGui::Button(sp_byp ? "Bypass: ON" : "Pedal: ON", ImVec2(84.0f, 28.0f))) {
                    dsp_engine.set_spice_bypass(!sp_byp);
                }
                record_topbar_item();
                if (!sp_byp) ImGui::PopStyleColor();

                // Quick NAM & IR top-bar slots
                ImGui::SameLine(0.0f, 6.0f);
                if (nam_info.loaded) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.25f, 0.46f, 1.0f));
                if (ImGui::Button(nam_info.loaded ? "NAM: On" : "NAM...", ImVec2(76.0f, 28.0f))) {
                    const std::wstring p = open_file_dialog(
                        hwnd, L"NAM Model (*.nam)\0*.nam\0All Files (*.*)\0*.*\0", L"Select NAM Amp Model");
                    if (!p.empty()) {
                        const double sr = (status.sample_rate > 0) ? static_cast<double>(status.sample_rate)
                                                                   : dsp_engine.config().sample_rate;
                        asset_loader.request_nam_model(p, wide_to_utf8(std::filesystem::path(p).filename().wstring()), sr);
                    }
                }
                record_topbar_item();
                if (nam_info.loaded) ImGui::PopStyleColor();

                ImGui::SameLine(0.0f, 4.0f);
                if (ir_info.loaded) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.25f, 0.46f, 1.0f));
                if (ImGui::Button(ir_info.loaded ? "IR: On" : "IR...", ImVec2(66.0f, 28.0f))) {
                    const std::wstring p = open_file_dialog(
                        hwnd, L"WAV Cabinet IR (*.wav)\0*.wav\0All Files (*.*)\0*.*\0", L"Select Cabinet IR WAV");
                    if (!p.empty()) {
                        const double sr = (status.sample_rate > 0) ? static_cast<double>(status.sample_rate)
                                                                   : dsp_engine.config().sample_rate;
                        asset_loader.request_ir_wav(p, wide_to_utf8(std::filesystem::path(p).filename().wstring()), sr);
                    }
                }
                record_topbar_item();
                if (ir_info.loaded) ImGui::PopStyleColor();

                ImGui::SameLine(0.0f, 6.0f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.30f, 0.31f, 0.68f, 1.0f));
                const char* import_btn_lbl = image_importer.is_busy() ? "AI..." : "Import AI";
                if (ImGui::Button(import_btn_lbl, ImVec2(80.0f, 28.0f))) {
                    ImGui::OpenPopup("##ImportAiPopup");
                }
                record_topbar_item();
                ImGui::PopStyleColor();
                if (ImGui::BeginPopup("##ImportAiPopup")) {
                    ImGui::BeginDisabled(image_importer.is_busy());
                    if (ImGui::MenuItem("Import Schematic from Image (AI)...")) {
                        if (llm_key_buf[0] == '\0') {
                            open_ai_settings_modal = true;
                            status_toast = "Set Vision LLM API key in AI Settings first.";
                        } else {
                            const std::wstring img_p = open_file_dialog(
                                hwnd,
                                L"Schematic Images (*.png;*.jpg;*.jpeg;*.webp)\0*.png;*.jpg;*.jpeg;*.webp\0All Files (*.*)\0*.*\0",
                                L"Select Pedal Schematic Image");
                            if (!img_p.empty()) {
                                image_importer.start_import(
                                    std::filesystem::path(img_p),
                                    llm_endpoint_buf,
                                    llm_model_buf,
                                    llm_key_buf);
                                status_toast = "Sending schematic image to Vision LLM...";
                            }
                        }
                    }
                    ImGui::EndDisabled();
                    if (ImGui::MenuItem("Vision / LLM API Settings...")) {
                        open_ai_settings_modal = true;
                    }
                    ImGui::EndPopup();
                }

                ImGui::SameLine(0.0f, 4.0f);
                if (ImGui::Button("Presets", ImVec2(62.0f, 28.0f))) {
                    ImGui::OpenPopup("##PresetSharePopup");
                }
                record_topbar_item();
                if (ImGui::BeginPopup("##PresetSharePopup")) {
                    if (ImGui::MenuItem("New Blank Preset...")) {
                        strncpy_s(preset_modal_name_buf, sizeof(preset_modal_name_buf), "My Custom Pedal", _TRUNCATE);
                        strncpy_s(preset_modal_author_buf, sizeof(preset_modal_author_buf), meta_author_buf, _TRUNCATE);
                        preset_modal_supply_v = 9.0f;
                        open_new_preset_modal = true;
                    }
                    if (ImGui::MenuItem("Save Current Preset to Library...")) {
                        strncpy_s(preset_modal_name_buf, sizeof(preset_modal_name_buf),
                                  active_project.meta.name.empty() ? "My Custom Pedal" : active_project.meta.name.c_str(),
                                  _TRUNCATE);
                        strncpy_s(preset_modal_author_buf, sizeof(preset_modal_author_buf),
                                  active_project.meta.author.c_str(), _TRUNCATE);
                        preset_modal_supply_v = static_cast<float>(active_project.meta.supply_voltage);
                        open_save_preset_modal = true;
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Import Preset (.psim / .json) & Add to Library...")) {
                        const std::wstring p = open_file_dialog(
                            hwnd,
                            L"ToneGrid Preset (*.psim;*.json)\0*.psim;*.json\0All Files (*.*)\0*.*\0",
                            L"Import Preset into Library");
                        if (!p.empty()) {
                            std::ifstream ifs(std::filesystem::path(p), std::ios::in | std::ios::binary);
                            if (ifs.is_open()) {
                                std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                                const std::string fname = wide_to_utf8(std::filesystem::path(p).filename().wstring());
                                if (load_project_json_text(content, fname, true)) {
                                    // Persist copy into %APPDATA%\ToneGrid\presets\ (Program Files safe!)
                                    std::error_code ec;
                                    const std::filesystem::path user_dir = tonegrid::ui::get_user_presets_dir();
                                    std::filesystem::create_directories(user_dir, ec);
                                    const std::filesystem::path dest = user_dir / std::filesystem::path(p).filename();
                                    std::ofstream ofs(dest, std::ios::binary);
                                    if (ofs.is_open()) {
                                        ofs << content;
                                        ofs.close();
                                        builtin_presets = scan_builtin_circuit_presets(resolved_assets_dir);
                                        status_toast = "Imported & added to user library: " + fname;
                                    }
                                }
                            } else {
                                status_toast = "Could not open preset file.";
                            }
                        }
                    }
                    if (ImGui::MenuItem("Export Shareable Preset (.psim)...")) {
                        const std::wstring p = save_file_dialog(
                            hwnd,
                            L"ToneGrid Preset (*.psim)\0*.psim\0SPICE Circuit (*.json)\0*.json\0All Files (*.*)\0*.*\0",
                            L"psim",
                            L"Export Shareable Preset");
                        if (!p.empty()) {
                            tonegrid::layout::sync_board_into_psim(active_project, active_board);
                            const std::filesystem::path out_path(p);
                            const bool as_v1 = (out_path.extension() == ".json");
                            const std::string payload = as_v1
                                                            ? tonegrid::layout::psim_to_spice_json(active_project)
                                                            : tonegrid::layout::serialize_psim_json(active_project);
                            std::ofstream ofs(out_path, std::ios::binary);
                            if (ofs.is_open()) {
                                ofs << payload;
                                status_toast = "Exported preset: " + wide_to_utf8(out_path.filename().wstring());
                            } else {
                                status_toast = "Failed to export preset.";
                            }
                        }
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Copy Preset JSON to Clipboard")) {
                        tonegrid::layout::sync_board_into_psim(active_project, active_board);
                        const std::string payload = tonegrid::layout::serialize_psim_json(active_project);
                        ImGui::SetClipboardText(payload.c_str());
                        status_toast = "Copied shareable .psim JSON to clipboard!";
                    }
                    if (ImGui::MenuItem("Paste Preset JSON from Clipboard")) {
                        const char* clip = ImGui::GetClipboardText();
                        if (clip != nullptr && clip[0] != '\0') {
                            if (load_project_json_text(std::string(clip), "Clipboard Preset", true)) {
                                status_toast = "Loaded preset from clipboard!";
                            }
                        } else {
                            status_toast = "Clipboard is empty.";
                        }
                    }
                    {
                        std::error_code ec;
                        const auto autosave_p = tonegrid::ui::get_autosave_recovery_path();
                        if (std::filesystem::exists(autosave_p, ec)) {
                            ImGui::Separator();
                            if (ImGui::MenuItem("Restore Last Crash Autosave")) {
                                std::ifstream ifs(autosave_p, std::ios::in | std::ios::binary);
                                if (ifs.is_open()) {
                                    std::string content(
                                        (std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                                    if (load_project_json_text(content, "Autosave Recovery", true)) {
                                        project_dirty = true;
                                        status_toast = "Restored last autosaved schematic!";
                                    }
                                }
                            }
                        }
                    }
                    ImGui::Separator();
                    if (ImGui::BeginMenu("Export Print SVG (1:1 mm)...")) {
                        auto save_svg_file = [&](const std::string& svg_text, const wchar_t* title_w, const std::string& kind) {
                            const std::wstring p = save_file_dialog(
                                hwnd, L"SVG Vector Print (*.svg)\0*.svg\0All Files (*.*)\0*.*\0", L"svg", title_w);
                            if (!p.empty()) {
                                std::ofstream ofs(std::filesystem::path(p), std::ios::binary | std::ios::trunc);
                                if (ofs.is_open()) {
                                    ofs << svg_text;
                                    status_toast = "Exported " + kind + ": " +
                                                   wide_to_utf8(std::filesystem::path(p).filename().wstring());
                                } else {
                                    status_toast = "Failed to write SVG file.";
                                }
                            }
                        };
                        if (ImGui::MenuItem("Stripboard 1:1 (Component / Top View)...")) {
                            if (active_board.type() != tonegrid::layout::BoardType::Stripboard) {
                                regenerate_board(tonegrid::layout::BoardType::Stripboard);
                            }
                            save_svg_file(
                                tonegrid::layout::export_stripboard_svg(active_board, active_layout_netlist, false),
                                L"Export 1:1 Stripboard Top View (SVG)", "Stripboard Top SVG");
                        }
                        if (ImGui::MenuItem("Stripboard 1:1 (Mirrored Copper Cut-Guide)...")) {
                            if (active_board.type() != tonegrid::layout::BoardType::Stripboard) {
                                regenerate_board(tonegrid::layout::BoardType::Stripboard);
                            }
                            save_svg_file(
                                tonegrid::layout::export_stripboard_svg(active_board, active_layout_netlist, true),
                                L"Export 1:1 Mirrored Copper Track-Cut Guide (SVG)", "Mirrored Copper SVG");
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("1590B Enclosure Drill Template (60.5x112.5mm)...")) {
                            save_svg_file(
                                tonegrid::layout::export_enclosure_drill_svg(
                                    active_layout_netlist, tonegrid::layout::EnclosureType::Hammond1590B),
                                L"Export 1590B 1:1 Drill Template (SVG)", "1590B Drill Template");
                        }
                        if (ImGui::MenuItem("1590BB Enclosure Drill Template (94.5x120mm)...")) {
                            save_svg_file(
                                tonegrid::layout::export_enclosure_drill_svg(
                                    active_layout_netlist, tonegrid::layout::EnclosureType::Hammond1590BB),
                                L"Export 1590BB 1:1 Drill Template (SVG)", "1590BB Drill Template");
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("Schematic Diagram (Vector SVG)...")) {
                            save_svg_file(
                                tonegrid::layout::export_schematic_svg(active_project),
                                L"Export Circuit Schematic (SVG)", "Schematic SVG");
                        }
                        ImGui::EndMenu();
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Open User Presets Folder (%APPDATA%)")) {
                        const auto udir = tonegrid::ui::get_user_presets_dir();
                        ShellExecuteW(hwnd, L"open", udir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    if (ImGui::MenuItem("About ToneGrid Studio v" TONEGRID_VERSION_STRING "...")) {
                        open_about_modal = true;
                    }
                    ImGui::EndPopup();
                }

                ImGui::SameLine(0.0f, 4.0f);
                if (ImGui::Button("Open", ImVec2(52.0f, 28.0f))) {
                    const std::wstring p = open_file_dialog(
                        hwnd,
                        L"ToneGrid Project (*.psim;*.json)\0*.psim;*.json\0All Files (*.*)\0*.*\0",
                        L"Open .psim Project or Circuit");
                    if (!p.empty()) {
                        selected_preset_idx = -1;
                        std::ifstream ifs(std::filesystem::path(p), std::ios::in | std::ios::binary);
                        if (ifs.is_open()) {
                            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                            load_project_json_text(
                                content, wide_to_utf8(std::filesystem::path(p).filename().wstring()), true);
                        } else {
                            status_toast = "Could not open file.";
                        }
                    }
                }
                record_topbar_item();
                ImGui::SameLine(0.0f, 4.0f);
                if (ImGui::Button("Save", ImVec2(52.0f, 28.0f))) {
                    const std::wstring p = save_file_dialog(
                        hwnd,
                        L"ToneGrid Project (*.psim)\0*.psim\0SPICE Netlist (*.json)\0*.json\0All Files (*.*)\0*.*\0",
                        L"psim",
                        L"Save Project (.psim)");
                    if (!p.empty()) {
                        tonegrid::layout::sync_board_into_psim(active_project, active_board);
                        const std::filesystem::path out_path(p);
                        const bool as_spice_v1 = (out_path.extension() == ".json");
                        const std::string payload = as_spice_v1
                                                        ? tonegrid::layout::psim_to_spice_json(active_project)
                                                        : tonegrid::layout::serialize_psim_json(active_project);
                        std::ofstream ofs(out_path, std::ios::binary);
                        if (ofs.is_open()) {
                            ofs << payload;
                            project_dirty = false;
                            clear_autosave_snapshot();
                            tonegrid::ui::push_recent_project(app_settings, wide_to_utf8(out_path.wstring()));
                            status_toast = "Saved " + wide_to_utf8(out_path.filename().wstring());
                        } else {
                            status_toast = "Failed to save file.";
                        }
                    }
                }
                record_topbar_item();

                // Antigravity / Fluent-style window caption buttons pinned to the top-right edge
                const float cap_x0 = tb_sz.x - kWinBtnsW;
                const float btn_w = 44.0f;
                const float btn_h = static_cast<float>(titlebar_px) - 1.0f;
                tdl->AddLine(
                    ImVec2(tb_pos.x + cap_x0 - 1.0f, tb_pos.y + 11.0f),
                    ImVec2(tb_pos.x + cap_x0 - 1.0f, tb_pos.y + btn_h - 11.0f),
                    tonegrid::ui::colors::kBorder,
                    1.0f);

                auto draw_caption_btn = [&](const char* id, int idx, int kind) -> bool {
                    ImGui::SetCursorPos(ImVec2(cap_x0 + static_cast<float>(idx) * btn_w, 0.0f));
                    const ImVec2 b0 = ImGui::GetCursorScreenPos();
                    const ImVec2 b1(b0.x + btn_w, b0.y + btn_h);
                    const bool clicked = ImGui::InvisibleButton(id, ImVec2(btn_w, btn_h));
                    const bool hov = ImGui::IsItemHovered();
                    const bool held = ImGui::IsItemActive();
                    record_topbar_item();

                    if (hov || held) {
                        ImU32 bg = (kind == 2)
                                       ? (held ? IM_COL32(180, 34, 34, 255) : IM_COL32(215, 42, 42, 255))
                                       : (held ? IM_COL32(46, 48, 62, 255) : IM_COL32(34, 35, 46, 255));
                        tdl->AddRectFilled(b0, b1, bg, 0.0f);
                    }
                    const ImU32 fg = (hov && kind == 2) ? IM_COL32(255, 255, 255, 255)
                                                        : (hov ? tonegrid::ui::colors::kTextPrimary
                                                               : IM_COL32(170, 174, 188, 255));
                    const float cx = b0.x + btn_w * 0.5f;
                    const float cy = b0.y + btn_h * 0.5f;
                    if (kind == 0) {
                        // Minimize glyph
                        tdl->AddLine(ImVec2(cx - 5.5f, cy + 0.5f), ImVec2(cx + 5.5f, cy + 0.5f), fg, 1.3f);
                    } else if (kind == 1) {
                        // Maximize / Restore glyph
                        if (IsZoomed(hwnd)) {
                            tdl->AddRect(ImVec2(cx - 5.0f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 5.0f), fg, 0.0f, 0, 1.25f);
                            tdl->AddLine(ImVec2(cx - 2.5f, cy - 5.0f), ImVec2(cx + 5.0f, cy - 5.0f), fg, 1.25f);
                            tdl->AddLine(ImVec2(cx + 5.0f, cy - 5.0f), ImVec2(cx + 5.0f, cy + 2.5f), fg, 1.25f);
                        } else {
                            tdl->AddRect(ImVec2(cx - 5.0f, cy - 5.0f), ImVec2(cx + 5.0f, cy + 5.0f), fg, 0.0f, 0, 1.25f);
                        }
                    } else {
                        // Close glyph
                        tdl->AddLine(ImVec2(cx - 5.0f, cy - 5.0f), ImVec2(cx + 5.0f, cy + 5.0f), fg, 1.35f);
                        tdl->AddLine(ImVec2(cx + 5.0f, cy - 5.0f), ImVec2(cx - 5.0f, cy + 5.0f), fg, 1.35f);
                    }
                    return clicked;
                };

                if (draw_caption_btn("##cap_min", 0, 0)) {
                    ShowWindow(hwnd, SW_MINIMIZE);
                }
                if (draw_caption_btn("##cap_max", 1, 1)) {
                    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                }
                if (draw_caption_btn("##cap_close", 2, 2)) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor();

            // =====================================================================
            // MAIN 3-COLUMN WORKSPACE BODY (8px inner padding)
            // =====================================================================
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.043f, 0.043f, 0.051f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
            ImGui::BeginChild(
                "##WorkspaceBody",
                ImVec2(0.0f, 0.0f),
                ImGuiChildFlags_AlwaysUseWindowPadding,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            const float body_h = std::max(240.0f, ImGui::GetContentRegionAvail().y);

            if (active_mode != WorkspaceMode::Simulate && active_mode != WorkspaceMode::Lab) {
                constexpr float kLeftW = 260.0f;
                constexpr float kRightW = 280.0f;
                const float center_w = std::max(320.0f, ImGui::GetContentRegionAvail().x - kLeftW - kRightW - 16.0f);

                // -----------------------------------------------------------------
                // LEFT SIDEBAR (260px): Parts Catalog + Reusable Circuit Templates
                // -----------------------------------------------------------------
                ImGui::BeginChild("##LeftPartsPanel", ImVec2(kLeftW, body_h), ImGuiChildFlags_Borders);
                {
                    if (ImGui::BeginTabBar("##LeftCatalogTabs")) {
                        if (ImGui::BeginTabItem("Parts")) {
                            ImGui::SetNextItemWidth(-1.0f);
                            ImGui::InputTextWithHint("##search_parts", "Search Components...", search_parts_buf, sizeof(search_parts_buf));

                            // Category filter pills
                            auto cat_pill = [&](const char* lbl, tonegrid::ui::PartCategory cat) {
                                const bool sel = (selected_category == cat);
                                if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                                if (ImGui::SmallButton(lbl)) selected_category = cat;
                                if (sel) ImGui::PopStyleColor();
                            };
                            cat_pill("All", tonegrid::ui::PartCategory::All);
                            ImGui::SameLine(0.0f, 4.0f);
                            cat_pill("Passives", tonegrid::ui::PartCategory::Passives);
                            ImGui::SameLine(0.0f, 4.0f);
                            cat_pill("Semis/Tube", tonegrid::ui::PartCategory::Semiconductors);
                            cat_pill("ICs", tonegrid::ui::PartCategory::ICs);
                            ImGui::SameLine(0.0f, 4.0f);
                            cat_pill("Pots & Jacks", tonegrid::ui::PartCategory::PotsAndJacks);

                            ImGui::Separator();
                            ImGui::Spacing();

                            // Scrollable 2-column Cirkit-style component card grid
                            ImGui::BeginChild("##PartsGridScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
                            const auto& catalog = tonegrid::ui::component_catalog();
                            const float card_w = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;
                            constexpr float kCardH = 88.0f;
                            int col_idx = 0;

                            for (std::size_t cat_idx = 0; cat_idx < catalog.size(); ++cat_idx) {
                                const auto& part = catalog[cat_idx];
                                if (selected_category != tonegrid::ui::PartCategory::All &&
                                    part.category != selected_category) {
                                    continue;
                                }
                                if (!contains_case_insensitive(part.display_name, search_parts_buf) &&
                                    !contains_case_insensitive(part.short_spec, search_parts_buf) &&
                                    !contains_case_insensitive(part.default_value, search_parts_buf)) {
                                    continue;
                                }

                                if (col_idx % 2 == 1) ImGui::SameLine(0.0f, 8.0f);
                                ++col_idx;

                                ImGui::PushID(part.key);
                                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                                const ImVec2 p1(p0.x + card_w, p0.y + kCardH);
                                ImGui::InvisibleButton("##part_card", ImVec2(card_w, kCardH));
                                const bool card_hov = ImGui::IsItemHovered();

                                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                                    const int idx_payload = static_cast<int>(cat_idx);
                                    ImGui::SetDragDropPayload(
                                        tonegrid::ui::kCatalogDragDropPayload, &idx_payload, sizeof(idx_payload));
                                    ImGui::Text("%s (%s)", part.display_name, part.default_value);
                                    ImGui::TextDisabled("Drop onto sheet or board");
                                    ImGui::EndDragDropSource();
                                }

                                ImDrawList* cdl = ImGui::GetWindowDrawList();
                                const ImU32 bg = card_hov ? IM_COL32(34, 34, 44, 255) : tonegrid::ui::colors::kBgInput;
                                const ImU32 brd = card_hov ? tonegrid::ui::colors::kAccent : tonegrid::ui::colors::kBorder;
                                cdl->AddRectFilled(p0, p1, bg, 8.0f);
                                cdl->AddRect(p0, p1, brd, 8.0f);

                                tonegrid::ui::draw_component_thumbnail(
                                    cdl,
                                    ImVec2(p0.x + 8.0f, p0.y + 6.0f),
                                    ImVec2(p1.x - 8.0f, p0.y + 46.0f),
                                    part.type,
                                    part.footprint,
                                    part.default_value);

                                const ImVec2 tw = ImGui::CalcTextSize(part.display_name);
                                cdl->AddText(
                                    ImVec2(p0.x + std::max(4.0f, (card_w - tw.x) * 0.5f), p0.y + 50.0f),
                                    tonegrid::ui::colors::kTextPrimary,
                                    part.display_name);
                                const ImVec2 sw = ImGui::CalcTextSize(part.short_spec);
                                cdl->AddText(
                                    ImVec2(p0.x + std::max(4.0f, (card_w - sw.x) * 0.5f), p0.y + 67.0f),
                                    tonegrid::ui::colors::kTextMuted,
                                    part.short_spec);

                                if (card_hov) {
                                    ImGui::SetTooltip("%s (%s)\nFootprint: %s\nDrag onto schematic or board",
                                        part.display_name, part.short_spec, part.footprint);
                                }
                                ImGui::PopID();
                            }
                            ImGui::EndChild();
                            ImGui::EndTabItem();
                        }

                        if (ImGui::BeginTabItem("Templates")) {
                            ImGui::TextDisabled("Drag onto Design sheet or click + Add:");
                            ImGui::Spacing();
                            ImGui::BeginChild("##TemplatesScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
                            const auto& tpls = tonegrid::ui::circuit_templates();
                            for (std::size_t ti = 0; ti < tpls.size(); ++ti) {
                                const auto& tpl = tpls[ti];
                                ImGui::PushID(tpl.key);
                                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.095f, 0.098f, 0.125f, 1.0f));
                                ImGui::BeginChild("##tpl_card", ImVec2(0.0f, 76.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                                {
                                    ImGui::PushFont(fonts.semibold);
                                    ImGui::TextUnformatted(tpl.name);
                                    ImGui::PopFont();
                                    ImGui::SameLine();
                                    ImGui::TextColored(ImVec4(0.55f, 0.62f, 1.0f, 1.0f), "[%s]", tpl.category);
                                    ImGui::TextWrapped("%s", tpl.summary);

                                    if (ImGui::SmallButton("+ Add to Sheet")) {
                                        push_undo_snapshot();
                                        float drop_x = 0.0f;
                                        for (const auto& [_, pl] : schematic_viewport.placements) {
                                            drop_x = std::max(drop_x, pl.gx + 10.0f);
                                        }
                                        status_toast = tonegrid::ui::stamp_template_into_project(
                                            static_cast<int>(ti), active_project, schematic_viewport, drop_x, 0.0f);
                                        canvas_viewport.selected_component_id = schematic_viewport.selected_component_id;
                                        schematic_viewport.needs_auto_fit = true;
                                        active_mode = WorkspaceMode::Design;
                                        regenerate_board(router_board_type);
                                        trigger_live_dsp_rebuild();
                                    }
                                    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                                        const int tidx = static_cast<int>(ti);
                                        ImGui::SetDragDropPayload(
                                            tonegrid::ui::kTemplateDragDropPayload, &tidx, sizeof(tidx));
                                        ImGui::Text("Template: %s", tpl.name);
                                        ImGui::TextDisabled("Drop onto Design schematic sheet");
                                        ImGui::EndDragDropSource();
                                    }
                                }
                                ImGui::EndChild();
                                ImGui::PopStyleColor();
                                ImGui::PopID();
                            }
                            ImGui::EndChild();
                            ImGui::EndTabItem();
                        }
                        ImGui::EndTabBar();
                    }
                }
                ImGui::EndChild();

                ImGui::SameLine(0.0f, 8.0f);

                // -----------------------------------------------------------------
                // CENTER INFINITE CANVAS: Schematic Editor (Design) or Board (BB/Strip)
                // -----------------------------------------------------------------
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.043f, 0.043f, 0.051f, 1.0f));
                ImGui::BeginChild("##CenterCanvasHost", ImVec2(center_w, body_h), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                {
                    if (active_mode == WorkspaceMode::Design) {
                        // SCHEMATIC DESIGN TOOLBAR ("как на бумажке")
                        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.078f, 0.094f, 1.0f));
                        ImGui::BeginChild("##SchematicToolbar", ImVec2(0.0f, 40.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                        {
                            ImGui::SetCursorPosY(6.0f);
                            if (!builtin_presets.empty()) {
                                const std::string preset_preview =
                                    (selected_preset_idx >= 0 &&
                                     static_cast<std::size_t>(selected_preset_idx) < builtin_presets.size())
                                        ? wide_to_utf8(builtin_presets[static_cast<std::size_t>(selected_preset_idx)].stem().wstring())
                                        : "Load Preset Circuit...";
                                ImGui::SetNextItemWidth(195.0f);
                                if (ImGui::BeginCombo("##sch_presets", preset_preview.c_str())) {
                                    for (std::size_t i = 0; i < builtin_presets.size(); ++i) {
                                        const bool sel = (selected_preset_idx == static_cast<int>(i));
                                        const std::string item_name = wide_to_utf8(builtin_presets[i].stem().wstring());
                                        if (ImGui::Selectable(item_name.c_str(), sel)) {
                                            selected_preset_idx = static_cast<int>(i);
                                            std::ifstream ifs(builtin_presets[i], std::ios::in | std::ios::binary);
                                            if (ifs.is_open()) {
                                                std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                                                load_project_json_text(
                                                    content,
                                                    wide_to_utf8(builtin_presets[i].filename().wstring()),
                                                    false);
                                            }
                                        }
                                    }
                                    ImGui::EndCombo();
                                }
                                ImGui::SameLine();
                            }

                            auto sch_tool_btn = [&](const char* lbl, tonegrid::ui::SchematicTool t) {
                                const bool on = (schematic_viewport.tool == t);
                                if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                                if (ImGui::Button(lbl)) {
                                    schematic_viewport.tool = t;
                                    schematic_viewport.has_wire_start = false;
                                }
                                if (on) ImGui::PopStyleColor();
                            };
                            sch_tool_btn("Select", tonegrid::ui::SchematicTool::Select);
                            ImGui::SameLine(0.0f, 3.0f);
                            sch_tool_btn("Wire", tonegrid::ui::SchematicTool::Wire);

                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::BeginDisabled(undo_stack.empty());
                            if (ImGui::Button("Undo")) perform_undo();
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Undo (Ctrl+Z)");
                            ImGui::EndDisabled();
                            ImGui::SameLine(0.0f, 2.0f);
                            ImGui::BeginDisabled(redo_stack.empty());
                            if (ImGui::Button("Redo")) perform_redo();
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Redo (Ctrl+Y)");
                            ImGui::EndDisabled();

                            ImGui::SameLine(0.0f, 6.0f);
                            if (ImGui::Button("Arrange")) {
                                push_undo_snapshot();
                                tonegrid::ui::auto_arrange_schematic(active_project, schematic_viewport);
                            }
                            ImGui::SameLine(0.0f, 4.0f);
                            if (ImGui::Button("Blank")) {
                                push_undo_snapshot();
                                active_project = tonegrid::layout::PsimProject{};
                                active_project.meta.name = "Custom Pedal";
                                active_project.meta.author = "ToneGrid User";
                                active_project.meta.supply_voltage = 9.0;
                                strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
                                schematic_viewport.placements.clear();
                                schematic_viewport.selected_ids.clear();
                                schematic_viewport.selected_component_id.clear();
                                canvas_viewport.selected_component_id.clear();
                                prop_synced_id.clear();
                                selected_preset_idx = -1;
                                active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                                active_bom.clear();
                                status_toast = "New blank schematic sheet — drag parts or templates from left!";
                            }
                            ImGui::SameLine(0.0f, 6.0f);
                            ImGui::Checkbox("Paper", &schematic_viewport.paper_mode);
                            ImGui::SameLine(0.0f, 4.0f);
                            if (ImGui::Button("-##szout", ImVec2(22.0f, 0.0f))) {
                                schematic_viewport.zoom = std::clamp(schematic_viewport.zoom / 1.15f, 0.35f, 2.6f);
                            }
                            ImGui::SameLine(0.0f, 2.0f);
                            if (ImGui::Button("Fit##sfit", ImVec2(30.0f, 0.0f))) {
                                schematic_viewport.needs_auto_fit = true;
                            }
                            ImGui::SameLine(0.0f, 2.0f);
                            if (ImGui::Button("+##szin", ImVec2(22.0f, 0.0f))) {
                                schematic_viewport.zoom = std::clamp(schematic_viewport.zoom * 1.15f, 0.35f, 2.6f);
                            }
                        }
                        ImGui::EndChild();
                        ImGui::PopStyleColor();

                        const ImVec2 avail = ImGui::GetContentRegionAvail();
                        const auto sch_edit = tonegrid::ui::draw_interactive_schematic_canvas(
                            active_project, schematic_viewport, ImVec2(avail.x, avail.y - 24.0f), push_undo_snapshot);
                        canvas_viewport.selected_component_id = schematic_viewport.selected_component_id;

                        if (sch_edit.project_mutated) {
                            if (sch_edit.dropped_catalog_index >= 0) {
                                const auto& catalog = tonegrid::ui::component_catalog();
                                if (static_cast<std::size_t>(sch_edit.dropped_catalog_index) < catalog.size()) {
                                    const auto& part = catalog[static_cast<std::size_t>(sch_edit.dropped_catalog_index)];
                                    if (std::string_view(part.type) != "Terminal") {
                                        int seq = 1;
                                        std::string new_id;
                                        while (true) {
                                            new_id = std::string(part.id_prefix) + std::to_string(seq++);
                                            bool exists = false;
                                            for (const auto& ec : active_project.components) {
                                                if (ec.id == new_id) { exists = true; break; }
                                            }
                                            if (!exists) break;
                                        }
                                        tonegrid::layout::PsimComponent new_pc;
                                        new_pc.id = new_id;
                                        new_pc.type = part.type;
                                        new_pc.label = new_id;
                                        new_pc.value = part.default_value;
                                        new_pc.model = (std::string_view(part.type) == "Diode" ||
                                                        std::string_view(part.type) == "OpAmp" ||
                                                        std::string_view(part.type) == "BJT" ||
                                                        std::string_view(part.type) == "JFET" ||
                                                        std::string_view(part.type) == "Triode")
                                                           ? part.default_value
                                                           : "";
                                        new_pc.footprint = part.footprint;
                                        if (std::string_view(part.type) == "Diode") {
                                            new_pc.pins = {{"anode", ""}, {"cathode", ""}};
                                        } else if (std::string_view(part.type) == "R" || std::string_view(part.type) == "C") {
                                            new_pc.pins = {{"a", ""}, {"b", ""}};
                                        } else if (std::string_view(part.type) == "Pot") {
                                            new_pc.pins = {{"cw", ""}, {"wiper", ""}, {"ccw", ""}};
                                        } else if (std::string_view(part.type) == "BJT") {
                                            new_pc.pins = {{"c", ""}, {"b", ""}, {"e", ""}};
                                        } else if (std::string_view(part.type) == "JFET") {
                                            new_pc.pins = {{"d", ""}, {"g", ""}, {"s", ""}};
                                        } else if (std::string_view(part.type) == "Triode") {
                                            new_pc.pins = {{"p", ""}, {"g", ""}, {"k", ""}};
                                        } else if (std::string_view(part.type) == "OpAmp" || std::string_view(part.type) == "IC") {
                                            new_pc.pins = {{"in_pos", ""}, {"in_neg", ""}, {"out", ""}};
                                        }
                                        active_project.components.push_back(std::move(new_pc));
                                        schematic_viewport.placements[new_id] = {sch_edit.dropped_gx, sch_edit.dropped_gy, 0};
                                        schematic_viewport.selected_component_id = new_id;
                                        canvas_viewport.selected_component_id = new_id;
                                        status_toast = "Added " + new_id + " (" + part.display_name + ") to schematic";
                                    } else {
                                        status_toast = "Right-click any pin on schematic to connect IN / OUT / GND / VCC";
                                    }
                                }
                            }
                            if (sch_edit.dropped_template_index >= 0) {
                                status_toast = tonegrid::ui::stamp_template_into_project(
                                    sch_edit.dropped_template_index,
                                    active_project,
                                    schematic_viewport,
                                    sch_edit.dropped_gx,
                                    sch_edit.dropped_gy);
                                canvas_viewport.selected_component_id = schematic_viewport.selected_component_id;
                            }
                            if (!sch_edit.status_message.empty()) {
                                status_toast = sch_edit.status_message;
                            }
                            tonegrid::layout::rebuild_psim_nets(active_project);
                            regenerate_board(router_board_type);
                            trigger_live_dsp_rebuild();
                        }

                        ImGui::TextDisabled(
                            "Box-Select | Ctrl+Z/Y Undo/Redo | Ctrl+C/V/D Copy/Dup | R Rotate | Del | Right-click: Swap Template%s%s",
                            status_toast.empty() ? "" : " | ",
                            status_toast.c_str());
                    } else {
                    // Compact Board top toolbar (Breadboard / Stripboard)
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.078f, 0.094f, 1.0f));
                    ImGui::BeginChild("##CanvasToolbar", ImVec2(0.0f, 40.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                    {
                        ImGui::SetCursorPosY(6.0f);
                        // Built-in pedal circuit presets selector
                        if (!builtin_presets.empty()) {
                            const std::string preset_preview =
                                (selected_preset_idx >= 0 &&
                                 static_cast<std::size_t>(selected_preset_idx) < builtin_presets.size())
                                    ? wide_to_utf8(builtin_presets[static_cast<std::size_t>(selected_preset_idx)].stem().wstring())
                                    : "Load Preset Circuit...";
                            ImGui::SetNextItemWidth(175.0f);
                            if (ImGui::BeginCombo("##canvas_presets", preset_preview.c_str())) {
                                for (std::size_t i = 0; i < builtin_presets.size(); ++i) {
                                    const bool sel = (selected_preset_idx == static_cast<int>(i));
                                    const std::string item_name = wide_to_utf8(builtin_presets[i].stem().wstring());
                                    if (ImGui::Selectable(item_name.c_str(), sel)) {
                                        selected_preset_idx = static_cast<int>(i);
                                        std::ifstream ifs(builtin_presets[i], std::ios::in | std::ios::binary);
                                        if (ifs.is_open()) {
                                            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                                            load_project_json_text(
                                                content,
                                                wide_to_utf8(builtin_presets[i].filename().wstring()),
                                                false);
                                        }
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                        }

                        // Stripboard pedal-enclosure layout variant selector + real mm size
                        if (active_board.type() == tonegrid::layout::BoardType::Stripboard) {
                            static constexpr const char* kStripStyleNames[] = {
                                "1590B Pedal (Compact)",
                                "1590BB (0 Cuts, Stacked)",
                                "Mini (Max Cuts)",
                                "Easy-Solder (x2)",
                            };
                            int style_idx = 0;
                            if (stripboard_style == tonegrid::layout::StripboardStyle::Pedal1590BB) style_idx = 1;
                            else if (stripboard_style == tonegrid::layout::StripboardStyle::CompactCuts) style_idx = 2;
                            else if (stripboard_style == tonegrid::layout::StripboardStyle::SpacedEasy) style_idx = 3;

                            ImGui::SetNextItemWidth(160.0f);
                            if (ImGui::BeginCombo("##strip_style", kStripStyleNames[style_idx])) {
                                for (int si = 0; si < 4; ++si) {
                                    if (ImGui::Selectable(kStripStyleNames[si], style_idx == si)) {
                                        if (si == 0) stripboard_style = tonegrid::layout::StripboardStyle::Pedal1590B;
                                        else if (si == 1) stripboard_style = tonegrid::layout::StripboardStyle::Pedal1590BB;
                                        else if (si == 2) stripboard_style = tonegrid::layout::StripboardStyle::CompactCuts;
                                        else stripboard_style = tonegrid::layout::StripboardStyle::SpacedEasy;
                                        regenerate_board(tonegrid::layout::BoardType::Stripboard);
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine();
                        }

                        // Interactive Canvas Tools: [Select] [Wire] [Cut]
                        auto tool_btn = [&](const char* lbl, tonegrid::ui::CanvasTool t) {
                            const bool on = (canvas_viewport.tool == t);
                            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                            if (ImGui::Button(lbl)) {
                                canvas_viewport.tool = t;
                                canvas_viewport.has_wire_start = false;
                            }
                            if (on) ImGui::PopStyleColor();
                        };
                        tool_btn("Select", tonegrid::ui::CanvasTool::Select);
                        ImGui::SameLine(0.0f, 3.0f);
                        tool_btn("Wire", tonegrid::ui::CanvasTool::Wire);
                        if (active_board.type() == tonegrid::layout::BoardType::Stripboard) {
                            ImGui::SameLine(0.0f, 3.0f);
                            tool_btn("Cut", tonegrid::ui::CanvasTool::TrackCut);
                        } else if (canvas_viewport.tool == tonegrid::ui::CanvasTool::TrackCut) {
                            canvas_viewport.tool = tonegrid::ui::CanvasTool::Select;
                        }
                        ImGui::SameLine(0.0f, 3.0f);
                        tool_btn("Beep", tonegrid::ui::CanvasTool::Continuity);

                        ImGui::SameLine(0.0f, 6.0f);
                        if (ImGui::Button("Route")) {
                            regenerate_board(router_board_type);
                        }
                        ImGui::SameLine(0.0f, 6.0f);
                        ImGui::Checkbox("IDs", &canvas_viewport.show_labels);
                        ImGui::SameLine(0.0f, 4.0f);
                        ImGui::Checkbox("Vals", &canvas_viewport.show_values);
                        ImGui::SameLine(0.0f, 6.0f);
                        if (ImGui::Button("-##zout", ImVec2(22.0f, 0.0f))) {
                            canvas_viewport.zoom = std::clamp(canvas_viewport.zoom / 1.15f, 0.45f, 2.8f);
                        }
                        ImGui::SameLine(0.0f, 2.0f);
                        if (ImGui::Button("Fit", ImVec2(30.0f, 0.0f))) {
                            canvas_viewport.zoom = 1.0f;
                            canvas_viewport.pan = ImVec2(60.0f, 50.0f);
                        }
                        ImGui::SameLine(0.0f, 2.0f);
                        if (ImGui::Button("+##zin", ImVec2(22.0f, 0.0f))) {
                            canvas_viewport.zoom = std::clamp(canvas_viewport.zoom * 1.15f, 0.45f, 2.8f);
                        }
                        ImGui::SameLine(0.0f, 6.0f);
                        if (active_validation.valid) {
                            ImGui::TextColored(ImVec4(0.133f, 0.773f, 0.369f, 1.0f), "OK");
                        } else {
                            ImGui::TextColored(ImVec4(0.937f, 0.267f, 0.267f, 1.0f), "ERR");
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleColor();

                    // v2.0.0 Step-by-Step DIY Build Guide & Continuity Probe Bar
                    tonegrid::ui::draw_build_guide_bar(v2_lab_state, canvas_viewport, active_board, fonts);

                    // Infinite Canvas Viewport with Drag-and-Drop, Wire, Cut, Continuity, Rotate, Delete + Undo snapshot
                    const ImVec2 avail = ImGui::GetContentRegionAvail();
                    EditorSnapshot pre_board_snap{
                        .project = active_project,
                        .board = active_board,
                        .schematic_placements = schematic_viewport.placements,
                    };
                    const auto canvas_edit = tonegrid::ui::draw_interactive_board_canvas(
                        active_board, active_validation, canvas_viewport, ImVec2(avail.x, avail.y - 24.0f));
                    if (canvas_edit.continuity_beep_triggered) {
                        dsp_engine.trigger_continuity_beep();
                        if (!canvas_edit.status_message.empty()) {
                            status_toast = canvas_edit.status_message;
                        }
                    }
                    schematic_viewport.selected_component_id = canvas_viewport.selected_component_id;
                    if (!canvas_viewport.dragging_component) {
                        board_drag_undo_pushed = false;
                    }

                    if (canvas_edit.board_mutated) {
                        if (!canvas_viewport.dragging_component || !board_drag_undo_pushed) {
                            if (undo_stack.size() >= kMaxUndoDepth) undo_stack.erase(undo_stack.begin());
                            undo_stack.push_back(std::move(pre_board_snap));
                            redo_stack.clear();
                            if (canvas_viewport.dragging_component) board_drag_undo_pushed = true;
                        }
                        if (canvas_edit.dropped_catalog_index >= 0) {
                            const auto& catalog = tonegrid::ui::component_catalog();
                            if (static_cast<std::size_t>(canvas_edit.dropped_catalog_index) < catalog.size()) {
                                const auto& part = catalog[static_cast<std::size_t>(canvas_edit.dropped_catalog_index)];
                                const auto dims = active_board.dimensions();
                                const auto hole = canvas_edit.dropped_hole;

                                if (std::string_view(part.type) == "Terminal") {
                                    active_board.add_terminal(tonegrid::layout::ExternalTerminal{
                                        .net_name = part.default_value,
                                        .pos = hole,
                                    });
                                    status_toast = std::string("Placed terminal ") + part.display_name;
                                } else {
                                    // Generate unique designator (e.g. R2, C4, U1)
                                    int seq = 1;
                                    std::string new_id;
                                    while (true) {
                                        new_id = std::string(part.id_prefix) + std::to_string(seq++);
                                        bool exists = false;
                                        for (const auto& ec : active_project.components) {
                                            if (ec.id == new_id) { exists = true; break; }
                                        }
                                        if (!exists) break;
                                    }

                                    tonegrid::layout::PlacedComponent placed;
                                    placed.id = new_id;
                                    placed.type = part.type;
                                    placed.value_label = tonegrid::layout::format_value_pretty(part.type, part.default_value);

                                    const bool is_bb = (active_board.type() == tonegrid::layout::BoardType::Breadboard);
                                    auto clamp_pos = [&](int c, int r) -> tonegrid::layout::GridPos {
                                        return {std::clamp(c, 0, dims.columns - 1), std::clamp(r, 0, dims.rows - 1)};
                                    };

                                    if (std::string_view(part.type) == "R" || std::string_view(part.type) == "C" ||
                                        std::string_view(part.type) == "Diode") {
                                        const auto p0 = clamp_pos(hole.col, hole.row);
                                        const auto p1 = is_bb ? clamp_pos(hole.col + 3, hole.row)
                                                              : clamp_pos(hole.col, hole.row + 2);
                                        if (std::string_view(part.type) == "Diode") {
                                            placed.pins = {{"anode", "", p0}, {"cathode", "", p1}};
                                        } else {
                                            placed.pins = {{"a", "", p0}, {"b", "", p1}};
                                        }
                                    } else if (std::string_view(part.type) == "Pot") {
                                        const int c0 = std::clamp(hole.col, 0, std::max(0, dims.columns - 3));
                                        const int r0 = std::clamp(hole.row, 0, std::max(0, dims.rows - 3));
                                        // Real 1-2-3 horizontal pin order on breadboard: 1=ccw, 2=wiper, 3=cw
                                        placed.pins = {
                                            {"ccw", "", is_bb ? clamp_pos(c0, hole.row) : clamp_pos(hole.col, r0)},
                                            {"wiper", "", is_bb ? clamp_pos(c0 + 1, hole.row) : clamp_pos(hole.col, r0 + 1)},
                                            {"cw", "", is_bb ? clamp_pos(c0 + 2, hole.row) : clamp_pos(hole.col, r0 + 2)},
                                        };
                                    } else if (std::string_view(part.type) == "BJT" || std::string_view(part.type) == "JFET" ||
                                               std::string_view(part.type) == "Triode") {
                                        const int c0 = std::clamp(hole.col, 0, std::max(0, dims.columns - 3));
                                        const int r0 = std::clamp(hole.row, 0, std::max(0, dims.rows - 3));
                                        if (std::string_view(part.type) == "BJT") {
                                            placed.pins = {
                                                {"e", "", is_bb ? clamp_pos(c0, hole.row) : clamp_pos(hole.col, r0)},
                                                {"b", "", is_bb ? clamp_pos(c0 + 1, hole.row) : clamp_pos(hole.col, r0 + 1)},
                                                {"c", "", is_bb ? clamp_pos(c0 + 2, hole.row) : clamp_pos(hole.col, r0 + 2)},
                                            };
                                        } else if (std::string_view(part.type) == "Triode") {
                                            placed.pins = {
                                                {"p", "", is_bb ? clamp_pos(c0, hole.row) : clamp_pos(hole.col, r0)},
                                                {"g", "", is_bb ? clamp_pos(c0 + 1, hole.row) : clamp_pos(hole.col, r0 + 1)},
                                                {"k", "", is_bb ? clamp_pos(c0 + 2, hole.row) : clamp_pos(hole.col, r0 + 2)},
                                            };
                                        } else {
                                            placed.pins = {
                                                {"d", "", is_bb ? clamp_pos(c0, hole.row) : clamp_pos(hole.col, r0)},
                                                {"s", "", is_bb ? clamp_pos(c0 + 1, hole.row) : clamp_pos(hole.col, r0 + 1)},
                                                {"g", "", is_bb ? clamp_pos(c0 + 2, hole.row) : clamp_pos(hole.col, r0 + 2)},
                                            };
                                        }
                                    } else if (std::string_view(part.type) == "OpAmp" || std::string_view(part.type) == "IC") {
                                        // Standard 8-pin DIP-8 straddling breadboard trench (rows 6 & 7) or 2 stripboard columns
                                        const int c0 = std::clamp(hole.col, 0, std::max(0, dims.columns - 4));
                                        const int r_top = is_bb ? 6 : std::clamp(hole.row, 0, std::max(0, dims.rows - 4));
                                        const int r_bot = is_bb ? 7 : r_top;
                                        if (is_bb) {
                                            placed.pins = {
                                                {"1", "", {c0 + 0, r_bot}}, {"2", "", {c0 + 1, r_bot}},
                                                {"3", "", {c0 + 2, r_bot}}, {"4", "", {c0 + 3, r_bot}},
                                                {"5", "", {c0 + 3, r_top}}, {"6", "", {c0 + 2, r_top}},
                                                {"7", "", {c0 + 1, r_top}}, {"8", "", {c0 + 0, r_top}},
                                            };
                                        } else {
                                            for (int k = 0; k < 4; ++k) {
                                                active_board.add_track_cut({c0 + 1, r_top + k});
                                            }
                                            placed.pins = {
                                                {"1", "", {c0, r_top + 0}}, {"2", "", {c0, r_top + 1}},
                                                {"3", "", {c0, r_top + 2}}, {"4", "", {c0, r_top + 3}},
                                                {"5", "", {c0 + 3, r_top + 3}}, {"6", "", {c0 + 3, r_top + 2}},
                                                {"7", "", {c0 + 3, r_top + 1}}, {"8", "", {c0 + 3, r_top + 0}},
                                            };
                                        }
                                    }

                                    tonegrid::layout::PsimComponent new_pc;
                                    new_pc.id = new_id;
                                    new_pc.type = part.type;
                                    new_pc.label = new_id;
                                    new_pc.value = part.default_value;
                                    new_pc.model = (std::string_view(part.type) == "Diode" ||
                                                    std::string_view(part.type) == "OpAmp" ||
                                                    std::string_view(part.type) == "BJT" ||
                                                    std::string_view(part.type) == "JFET" ||
                                                    std::string_view(part.type) == "Triode")
                                                       ? part.default_value
                                                       : "";
                                    new_pc.footprint = part.footprint;
                                    for (const auto& pp : placed.pins) {
                                        new_pc.pins.push_back({pp.pin_name, pp.net_name});
                                    }
                                    active_project.components.push_back(std::move(new_pc));
                                    active_board.add_component(std::move(placed));
                                    canvas_viewport.selected_component_id = new_id;
                                    status_toast = "Placed " + new_id + " (" + part.display_name + ")";
                                }
                            }
                        }

                        if (!canvas_edit.deleted_component_id.empty()) {
                            auto& comps = active_project.components;
                            comps.erase(
                                std::remove_if(comps.begin(), comps.end(), [&](const auto& c) {
                                    return c.id == canvas_edit.deleted_component_id;
                                }),
                                comps.end());
                            prop_synced_id.clear();
                        }

                        if (!canvas_edit.status_message.empty()) {
                            status_toast = canvas_edit.status_message;
                        }

                        // Re-extract electrical connectivity directly from the physical board
                        active_validation = tonegrid::layout::extract_physical_nets(active_board);
                        tonegrid::layout::sync_board_into_psim(active_project, active_board, /*sync_electrical_nets=*/true);
                        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
                        trigger_live_dsp_rebuild();
                    }

                    {
                        const auto bd = active_board.dimensions();
                        if (active_board.type() == tonegrid::layout::BoardType::Stripboard) {
                            const float w_mm = static_cast<float>(bd.columns) * 2.54f;
                            const float h_mm = static_cast<float>(bd.rows) * 2.54f;
                            const char* fit = (w_mm <= 52.0f && h_mm <= 80.0f) || (h_mm <= 52.0f && w_mm <= 80.0f)
                                                  ? "Fits 1590B"
                                                  : ((w_mm <= 82.0f && h_mm <= 105.0f) ? "Fits 1590BB" : "Large Enclosure");
                            ImGui::TextDisabled(
                                "Stripboard: %dx%d holes (%.0fx%.0f mm - %s) | Cuts: %zu%s%s",
                                bd.columns, bd.rows, w_mm, h_mm, fit, active_board.track_cuts().size(),
                                status_toast.empty() ? "" : " | ",
                                status_toast.c_str());
                        } else {
                            ImGui::TextDisabled(
                                "Breadboard: %d cols | Real IC (1-4/8-5) & Pot/Transistor (1-2-3) pins%s%s",
                                bd.columns,
                                status_toast.empty() ? "" : " | ",
                                status_toast.c_str());
                        }
                    }
                    } // end Board mode
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();

                ImGui::SameLine(0.0f, 8.0f);

                // -----------------------------------------------------------------
                // RIGHT SIDEBAR (280px): Properties + BOM (Parts List)
                // -----------------------------------------------------------------
                ImGui::BeginChild("##RightInspectorPanel", ImVec2(kRightW, body_h), ImGuiChildFlags_Borders);
                {
                    if (ImGui::BeginTabBar("##RightInspectorTabs")) {
                        if (ImGui::BeginTabItem("Properties")) {
                            ImGui::Spacing();
                            // Selected Component Live Properties Editor
                            tonegrid::layout::PsimComponent* sel_psim = nullptr;
                            tonegrid::layout::PlacedComponent* sel_placed = nullptr;
                            if (!canvas_viewport.selected_component_id.empty()) {
                                for (auto& pc : active_project.components) {
                                    if (pc.id == canvas_viewport.selected_component_id) {
                                        sel_psim = &pc;
                                        break;
                                    }
                                }
                                sel_placed = active_board.find_component_mut(canvas_viewport.selected_component_id);
                            }

                            if (sel_psim != nullptr) {
                                if (prop_synced_id != sel_psim->id) {
                                    prop_synced_id = sel_psim->id;
                                    strncpy_s(prop_label_buf, sizeof(prop_label_buf), sel_psim->label.c_str(), _TRUNCATE);
                                    strncpy_s(prop_value_buf, sizeof(prop_value_buf), sel_psim->value.c_str(), _TRUNCATE);
                                }

                                ImGui::PushFont(fonts.semibold);
                                ImGui::Text("%s (%s)", sel_psim->id.c_str(), sel_psim->type.c_str());
                                ImGui::PopFont();
                                ImGui::Separator();

                                bool changed_electrical = false;
                                ImGui::SetNextItemWidth(-1.0f);
                                ImGui::TextDisabled("Label");
                                ImGui::SetNextItemWidth(-1.0f);
                                if (ImGui::InputText("##prop_lbl", prop_label_buf, sizeof(prop_label_buf),
                                                     ImGuiInputTextFlags_EnterReturnsTrue) ||
                                    ImGui::IsItemDeactivatedAfterEdit()) {
                                    sel_psim->label = prop_label_buf;
                                    changed_electrical = true;
                                }

                                if (sel_psim->type == "R" || sel_psim->type == "C" || sel_psim->type == "Pot") {
                                    ImGui::TextDisabled("Value (e.g. 4.7k, 47nF, 100u, 1M)");
                                    ImGui::PushFont(fonts.mono);
                                    ImGui::SetNextItemWidth(-1.0f);
                                    const bool commit_val =
                                        ImGui::InputText("##prop_val", prop_value_buf, sizeof(prop_value_buf),
                                                         ImGuiInputTextFlags_EnterReturnsTrue) ||
                                        ImGui::IsItemDeactivatedAfterEdit();
                                    ImGui::PopFont();

                                    double preview_num = 0.0;
                                    const bool valid_eng = tonegrid::layout::parse_engineering_value(prop_value_buf, preview_num) &&
                                                           preview_num > 0.0;
                                    if (valid_eng) {
                                        ImGui::PushFont(fonts.mono);
                                        ImGui::TextColored(ImVec4(0.133f, 0.773f, 0.369f, 1.0f), "= %s",
                                            tonegrid::layout::format_engineering_pretty(sel_psim->type, preview_num).c_str());
                                        ImGui::PopFont();
                                        if (commit_val && sel_psim->value != prop_value_buf) {
                                            push_undo_snapshot();
                                            sel_psim->value = prop_value_buf;
                                            sel_psim->footprint = tonegrid::layout::infer_default_footprint(sel_psim->type, sel_psim->value);
                                            if (sel_placed != nullptr) {
                                                sel_placed->value_label = tonegrid::layout::format_value_pretty(sel_psim->type, sel_psim->value);
                                            }
                                            changed_electrical = true;
                                        }
                                    } else {
                                        ImGui::TextColored(ImVec4(0.937f, 0.267f, 0.267f, 1.0f), "Invalid engineering value");
                                    }
                                } else if (sel_psim->type == "Diode" || sel_psim->type == "OpAmp" ||
                                           sel_psim->type == "BJT" || sel_psim->type == "JFET" ||
                                           sel_psim->type == "Triode") {
                                    static constexpr const char* kDiodeModels[] = {"1N4148", "LED", "1N34A", "1N4001"};
                                    static constexpr const char* kOpAmpModels[] = {"TL072", "JRC4558", "NE5532", "LM741", "LM308", "LM386"};
                                    static constexpr const char* kBjtModels[] = {"2N5088", "2N3904", "BC547"};
                                    static constexpr const char* kJfetModels[] = {"J201", "2N5457"};
                                    static constexpr const char* kTriodeModels[] = {"12AX7", "12AU7", "12AT7", "6N2P"};

                                    const char* const* models = kOpAmpModels;
                                    int model_count = 6;
                                    if (sel_psim->type == "Diode") { models = kDiodeModels; model_count = 4; }
                                    else if (sel_psim->type == "BJT") { models = kBjtModels; model_count = 3; }
                                    else if (sel_psim->type == "JFET") { models = kJfetModels; model_count = 2; }
                                    else if (sel_psim->type == "Triode") { models = kTriodeModels; model_count = 4; }

                                    ImGui::TextDisabled("Model");
                                    ImGui::SetNextItemWidth(-1.0f);
                                    if (ImGui::BeginCombo("##prop_model", sel_psim->model.empty() ? sel_psim->value.c_str() : sel_psim->model.c_str())) {
                                        for (int mi = 0; mi < model_count; ++mi) {
                                            const bool msel = (sel_psim->model == models[mi] || sel_psim->value == models[mi]);
                                            if (ImGui::Selectable(models[mi], msel)) {
                                                push_undo_snapshot();
                                                sel_psim->model = models[mi];
                                                sel_psim->value = models[mi];
                                                sel_psim->footprint = tonegrid::layout::infer_default_footprint(sel_psim->type, models[mi]);
                                                if (sel_placed != nullptr) {
                                                    sel_placed->value_label = models[mi];
                                                }
                                                changed_electrical = true;
                                            }
                                        }
                                        ImGui::EndCombo();
                                    }
                                }

                                if (changed_electrical) {
                                    active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                                    active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
                                    trigger_live_dsp_rebuild();
                                    status_toast = "Updated " + sel_psim->id + " -> " +
                                                   tonegrid::layout::format_value_pretty(sel_psim->type, sel_psim->value);
                                }

                                ImGui::PushFont(fonts.mono);
                                ImGui::TextDisabled("Footprint: %s | Rot: %d\xC2\xB0",
                                    sel_psim->footprint.c_str(), sel_psim->rotation);
                                ImGui::PopFont();

                                if (ImGui::Button("Rotate 90\xC2\xB0 (R)", ImVec2(124.0f, 26.0f))) {
                                    push_undo_snapshot();
                                    if (active_mode == WorkspaceMode::Design) {
                                        if (auto it = schematic_viewport.placements.find(sel_psim->id);
                                            it != schematic_viewport.placements.end()) {
                                            it->second.rotation = (it->second.rotation + 90) % 360;
                                            status_toast = "Rotated " + sel_psim->id;
                                        }
                                    } else if (tonegrid::ui::rotate_component_90_cw(active_board, sel_psim->id)) {
                                        active_validation = tonegrid::layout::extract_physical_nets(active_board);
                                        tonegrid::layout::sync_board_into_psim(active_project, active_board, true);
                                        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                                        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
                                        trigger_live_dsp_rebuild();
                                        status_toast = "Rotated " + sel_psim->id;
                                    }
                                }
                                ImGui::SameLine();
                                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.18f, 0.90f));
                                if (ImGui::Button("Delete", ImVec2(114.0f, 26.0f))) {
                                    push_undo_snapshot();
                                    const std::string del_id = sel_psim->id;
                                    active_board.remove_component(del_id);
                                    schematic_viewport.placements.erase(del_id);
                                    active_project.components.erase(
                                        std::remove_if(active_project.components.begin(), active_project.components.end(),
                                            [&](const auto& c) { return c.id == del_id; }),
                                        active_project.components.end());
                                    canvas_viewport.selected_component_id.clear();
                                    schematic_viewport.selected_component_id.clear();
                                    prop_synced_id.clear();
                                    sel_psim = nullptr;
                                    sel_placed = nullptr;
                                    if (active_mode == WorkspaceMode::Design) {
                                        tonegrid::layout::rebuild_psim_nets(active_project);
                                        regenerate_board(router_board_type);
                                    } else {
                                        active_validation = tonegrid::layout::extract_physical_nets(active_board);
                                        tonegrid::layout::sync_board_into_psim(active_project, active_board, true);
                                        active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                                        active_bom = tonegrid::ui::build_bom_from_netlist(active_layout_netlist);
                                    }
                                    trigger_live_dsp_rebuild();
                                    status_toast = "Deleted " + del_id;
                                }
                                ImGui::PopStyleColor();

                                if (sel_psim != nullptr) {
                                    if (sel_psim->type == "OpAmp" || sel_psim->type == "IC") {
                                        if (const auto* spec = tonegrid::ui::find_ic_spec(
                                                sel_psim->model.empty() ? sel_psim->value : sel_psim->model)) {
                                            ImGui::Spacing();
                                            ImGui::TextColored(ImVec4(0.55f, 0.65f, 1.0f, 1.0f), "%s (%s)",
                                                spec->category.c_str(), spec->package.c_str());
                                            ImGui::TextWrapped("%s", spec->description.c_str());
                                            ImGui::PushFont(fonts.mono);
                                            for (const auto& ip : spec->pins) {
                                                ImGui::TextDisabled("  #%d %-9s", ip.number, ip.name.c_str());
                                            }
                                            ImGui::PopFont();
                                        }
                                    }
                                    ImGui::Spacing();
                                    ImGui::TextDisabled("Pin Nets (editable):");
                                    ImGui::PushFont(fonts.mono);
                                    bool pin_net_edited = false;
                                    for (std::size_t pi = 0; pi < sel_psim->pins.size(); ++pi) {
                                        char net_buf[48] = "";
                                        strncpy_s(net_buf, sizeof(net_buf), sel_psim->pins[pi].net_name.c_str(), _TRUNCATE);
                                        ImGui::PushID(static_cast<int>(pi));
                                        ImGui::AlignTextToFramePadding();
                                        ImGui::Text("%-7s", sel_psim->pins[pi].pin_name.c_str());
                                        ImGui::SameLine();
                                        ImGui::SetNextItemWidth(-1.0f);
                                        if (ImGui::InputText("##pin_net", net_buf, sizeof(net_buf),
                                                             ImGuiInputTextFlags_EnterReturnsTrue) ||
                                            ImGui::IsItemDeactivatedAfterEdit()) {
                                            if (sel_psim->pins[pi].net_name != net_buf) {
                                                push_undo_snapshot();
                                                sel_psim->pins[pi].net_name = net_buf;
                                                pin_net_edited = true;
                                            }
                                        }
                                        ImGui::PopID();
                                    }
                                    ImGui::PopFont();
                                    if (pin_net_edited) {
                                        tonegrid::layout::rebuild_psim_nets(active_project);
                                        regenerate_board(router_board_type);
                                        trigger_live_dsp_rebuild();
                                        status_toast = "Updated pin nets for " + sel_psim->id;
                                    }
                                }
                            } else {
                                ImGui::PushFont(fonts.semibold);
                                ImGui::TextUnformatted("Project Metadata (.psim)");
                                ImGui::PopFont();
                                ImGui::Separator();
                                ImGui::TextDisabled("Pedal Name");
                                ImGui::SetNextItemWidth(-1.0f);
                                if (ImGui::InputText("##meta_name", meta_name_buf, sizeof(meta_name_buf))) {
                                    active_project.meta.name = meta_name_buf;
                                    active_layout_netlist.name = meta_name_buf;
                                }
                                ImGui::TextDisabled("Author");
                                ImGui::SetNextItemWidth(-1.0f);
                                if (ImGui::InputText("##meta_author", meta_author_buf, sizeof(meta_author_buf))) {
                                    active_project.meta.author = meta_author_buf;
                                }
                                ImGui::TextDisabled("Supply Voltage (VCC / B+)");
                                auto rail_btn = [&](const char* lbl, double v) {
                                    const bool on = (std::fabs(active_project.meta.supply_voltage - v) < 0.5);
                                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                                    if (ImGui::SmallButton(lbl)) {
                                        active_project.meta.supply_voltage = v;
                                        trigger_live_dsp_rebuild();
                                        status_toast = std::string("Supply set to ") + lbl;
                                    }
                                    if (on) ImGui::PopStyleColor();
                                };
                                rail_btn("9V", 9.0); ImGui::SameLine(0.0f, 4.0f);
                                rail_btn("12V", 12.0); ImGui::SameLine(0.0f, 4.0f);
                                rail_btn("18V", 18.0); ImGui::SameLine(0.0f, 4.0f);
                                rail_btn("250V Tube", 250.0);
                                ImGui::TextDisabled("Click any part on canvas to edit its value.");
                            }

                            if (!project_warnings.empty()) {
                                ImGui::Spacing();
                                ImGui::Separator();
                                ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.04f, 1.0f), "Warnings (%zu):", project_warnings.size());
                                for (const auto& w : project_warnings) {
                                    ImGui::TextWrapped("- %s", w.c_str());
                                }
                            }

                            if (!spice_load_error.empty()) {
                                ImGui::Spacing();
                                ImGui::TextColored(ImVec4(0.94f, 0.27f, 0.27f, 1.0f), "SPICE: %s", spice_load_error.c_str());
                            }

                            ImGui::Spacing();
                            ImGui::Separator();
                            ImGui::Spacing();

                            ImGui::Checkbox("Show labels on circuit", &canvas_viewport.show_labels);

                            // Live Pedal Knobs preview if SPICE circuit loaded
                            if (spice_info.loaded && !spice_info.pots.empty()) {
                                ImGui::Spacing();
                                ImGui::Separator();
                                ImGui::PushFont(fonts.semibold);
                                ImGui::TextUnformatted("Live Pedal Knobs");
                                ImGui::PopFont();
                                for (std::size_t p = 0; p < spice_info.pots.size(); ++p) {
                                    if (p % 2 == 1) ImGui::SameLine(0.0f, 16.0f);
                                    float v = dsp_engine.spice_processor().pot_position(p);
                                    const std::string kid = "insp_knob_" + spice_info.pots[p].id;
                                    if (tonegrid::ui::draw_rotary_knob(
                                            kid.c_str(),
                                            spice_info.pots[p].label.c_str(),
                                            &v, 0.0f, 1.0f,
                                            static_cast<float>(spice_info.pots[p].default_position),
                                            22.0f, "%.1f")) {
                                        dsp_engine.spice_processor().set_pot_position(p, v);
                                    }
                                }
                            }

                            // Auto-Route Variants selector
                            if (!layout_candidates.empty()) {
                                ImGui::Spacing();
                                ImGui::Separator();
                                ImGui::PushFont(fonts.semibold);
                                ImGui::TextUnformatted("Layout Variants");
                                ImGui::PopFont();
                                for (std::size_t i = 0; i < layout_candidates.size(); ++i) {
                                    const bool sel = (selected_candidate_idx == static_cast<int>(i));
                                    if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                                    char lbl[128];
                                    std::snprintf(lbl, sizeof(lbl), "#%zu %s##rv",
                                        i + 1, layout_candidates[i].variant_label.c_str());
                                    if (ImGui::Button(lbl, ImVec2(-1.0f, 0.0f))) {
                                        selected_candidate_idx = static_cast<int>(i);
                                        active_board = layout_candidates[i].board;
                                        active_validation = layout_candidates[i].validation;
                                        tonegrid::layout::sync_board_into_psim(active_project, active_board);
                                    }
                                    if (sel) ImGui::PopStyleColor();
                                }
                                const auto& m = layout_candidates[static_cast<std::size_t>(selected_candidate_idx)].metrics;
                                ImGui::PushFont(fonts.mono);
                                ImGui::TextDisabled("Size: %dx%d | Cuts: %d | Jumpers: %d",
                                    m.used_columns, m.used_rows, m.track_cuts, m.jumpers);
                                ImGui::TextDisabled("Leg Span: %d (max %d) | Score: %.0f",
                                    m.total_leg_span, m.max_leg_span, m.penalty_score);
                                ImGui::PopFont();
                            }

                            ImGui::EndTabItem();
                        }

                        if (ImGui::BeginTabItem("BOM (Parts List)")) {
                            ImGui::Spacing();
                            if (ImGui::Button("Copy BOM", ImVec2(120.0f, 28.0f))) {
                                const std::string txt =
                                    tonegrid::ui::format_bom_plain_text(active_bom, active_layout_netlist.name);
                                ImGui::SetClipboardText(txt.c_str());
                                status_toast = "BOM copied to clipboard.";
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Export CSV", ImVec2(120.0f, 28.0f))) {
                                const std::wstring path = save_file_dialog(
                                    hwnd, L"CSV File (*.csv)\0*.csv\0All Files (*.*)\0*.*\0", L"csv", L"Export BOM as CSV");
                                if (!path.empty()) {
                                    std::ofstream ofs(std::filesystem::path(path), std::ios::binary);
                                    ofs << tonegrid::ui::format_bom_csv(active_bom);
                                    status_toast = "BOM exported to CSV.";
                                }
                            }

                            ImGui::Spacing();
                            ImGui::PushFont(fonts.mono);
                            if (ImGui::BeginTable("##BomTable", 3,
                                    ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                                ImGui::TableSetupColumn("Part", ImGuiTableColumnFlags_WidthStretch, 1.1f);
                                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                                ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 34.0f);
                                ImGui::TableHeadersRow();

                                int total_qty = 0;
                                for (const auto& entry : active_bom) {
                                    ImGui::TableNextRow();
                                    ImGui::TableNextColumn();
                                    ImGui::TextUnformatted(entry.type.c_str());
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Footprint: %s\nDesignators: %s",
                                            entry.footprint.c_str(), entry.designators.c_str());
                                    }
                                    ImGui::TableNextColumn();
                                    ImGui::TextUnformatted(entry.value_display.c_str());
                                    ImGui::TableNextColumn();
                                    ImGui::Text("x%d", entry.quantity);
                                    total_qty += entry.quantity;
                                }
                                ImGui::EndTable();
                                (void)total_qty;
                            }
                            ImGui::PopFont();
                            ImGui::EndTabItem();
                        }
                        ImGui::EndTabBar();
                    }
                }
                ImGui::EndChild();
            } else if (active_mode == WorkspaceMode::Simulate) {
                // =================================================================
                // [SIMULATE] MODE — Full TONE3000 Audio Rack + A/B + FFT + AI Debugger
                // =================================================================
                const float col_w = (ImGui::GetContentRegionAvail().x - 10.0f) * 0.5f;

                // Left Studio Column: Audio I/O + DI Library + Gain Staging & VU Meters
                ImGui::BeginChild("##SimLeftCol", ImVec2(col_w, body_h), ImGuiChildFlags_Borders);
                {
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("Audio I/O (WASAPI)");
                    ImGui::PopFont();
                    ImGui::SameLine();
                    if (status.running) {
                        const float lat = (status.sample_rate > 0)
                                              ? (1000.0f * static_cast<float>(status.buffer_frames) /
                                                 static_cast<float>(status.sample_rate))
                                              : 0.0f;
                        ImGui::TextColored(ImVec4(0.133f, 0.773f, 0.369f, 1.0f),
                            "[RUNNING %u Hz | %u fr (~%.1f ms RT) | CPU %.1f%% (pk %.0f%%) | XRUN %u]",
                            status.sample_rate,
                            status.buffer_frames,
                            status.round_trip_latency_ms > 0.0f ? status.round_trip_latency_ms : lat,
                            status.cpu_load_percent,
                            status.peak_cpu_percent,
                            status.xrun_count);
                        if (status.xrun_count > 0) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Reset##xr")) {
                                audio_io.clear_telemetry();
                            }
                        }
                    } else {
                        ImGui::TextDisabled("[STOPPED]");
                    }
                    if (!status.last_error.empty()) {
                        ImGui::TextColored(ImVec4(0.94f, 0.27f, 0.27f, 1.0f), "Error: %s", status.last_error.c_str());
                    }

                    bool restart_audio = false;
                    const auto& cap_devs = audio_io.capture_devices();
                    const auto& pb_devs = audio_io.playback_devices();

                    const char* cap_prev =
                        (selected_capture >= 0 && static_cast<std::size_t>(selected_capture) < cap_devs.size())
                            ? cap_devs[static_cast<std::size_t>(selected_capture)].name.c_str()
                            : "(No capture device)";
                    if (ImGui::BeginCombo("Input", cap_prev)) {
                        for (std::size_t i = 0; i < cap_devs.size(); ++i) {
                            const bool sel = (selected_capture == static_cast<int>(i));
                            if (ImGui::Selectable(cap_devs[i].name.c_str(), sel)) {
                                selected_capture = static_cast<int>(i);
                                if (status.running) restart_audio = true;
                            }
                        }
                        ImGui::EndCombo();
                    }

                    const char* pb_prev =
                        (selected_playback >= 0 && static_cast<std::size_t>(selected_playback) < pb_devs.size())
                            ? pb_devs[static_cast<std::size_t>(selected_playback)].name.c_str()
                            : "(No playback device)";
                    if (ImGui::BeginCombo("Output", pb_prev)) {
                        for (std::size_t i = 0; i < pb_devs.size(); ++i) {
                            const bool sel = (selected_playback == static_cast<int>(i));
                            if (ImGui::Selectable(pb_devs[i].name.c_str(), sel)) {
                                selected_playback = static_cast<int>(i);
                                if (status.running) restart_audio = true;
                            }
                        }
                        ImGui::EndCombo();
                    }

                    constexpr const char* kChModes[] = {"Ch 1 (Guitar)", "Ch 2 (Right)", "Stereo Mix"};
                    int ch_mode = static_cast<int>(dsp_engine.input_channel_mode());
                    ImGui::SetNextItemWidth(160.0f);
                    if (ImGui::Combo("Channel", &ch_mode, kChModes, 3)) {
                        dsp_engine.set_input_channel_mode(static_cast<tonegrid::dsp::InputChannelMode>(ch_mode));
                    }
                    ImGui::SameLine();
                    constexpr const char* kBufLbls[] = {"64", "128", "256", "512"};
                    ImGui::SetNextItemWidth(80.0f);
                    if (ImGui::Combo("Buffer", &selected_buffer_idx, kBufLbls, 4)) {
                        if (status.running) restart_audio = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::Checkbox("Exclusive", &exclusive_mode) && status.running) {
                        restart_audio = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Refresh##adev")) {
                        g_audioDevicesChanged = true;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Refresh Windows Audio / USB Devices");
                    if (restart_audio) {
                        audio_io.start_duplex(selected_capture, selected_playback,
                            kBufferOptions[static_cast<std::size_t>(selected_buffer_idx)], exclusive_mode);
                    }

                    ImGui::Separator();

                    // v2.0.0 Pre-Chain Dry DI Mini-Looper
                    tonegrid::ui::draw_di_looper_strip(
                        dsp_engine,
                        status.sample_rate > 0 ? static_cast<double>(status.sample_rate) : dsp_engine.config().sample_rate,
                        fonts);
                    ImGui::Separator();

                    // Signal Source & DI Library
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("Signal Source & DI Library (-18 dBFS Auto-Level)");
                    ImGui::PopFont();
                    int src_int = static_cast<int>(dsp_engine.signal_source());
                    if (ImGui::RadioButton("Live Guitar", &src_int, 0)) {
                        dsp_engine.set_signal_source(tonegrid::dsp::SignalSource::LiveGuitar);
                    }
                    ImGui::SameLine();
                    if (ImGui::RadioButton("DI File", &src_int, 1)) {
                        dsp_engine.set_signal_source(tonegrid::dsp::SignalSource::DiFile);
                    }
                    ImGui::SameLine();
                    bool mon = dsp_engine.bypass_monitoring();
                    if (ImGui::Checkbox("Monitor Out", &mon)) dsp_engine.set_bypass_monitoring(mon);

                    if (ImGui::Button("Load WAV...", ImVec2(110.0f, 26.0f))) {
                        const std::wstring p = open_file_dialog(
                            hwnd, L"WAV Audio (*.wav)\0*.wav\0All Files (*.*)\0*.*\0", L"Select DI WAV File");
                        if (!p.empty()) {
                            selected_di_preset_idx = -1;
                            asset_loader.request_di_wav(p, wide_to_utf8(std::filesystem::path(p).filename().wstring()));
                        }
                    }
                    ImGui::SameLine();
                    const auto& di_presets = tonegrid::dsp::builtin_di_presets();
                    const char* di_prev =
                        (selected_di_preset_idx >= 0 && static_cast<std::size_t>(selected_di_preset_idx) < di_presets.size())
                            ? di_presets[static_cast<std::size_t>(selected_di_preset_idx)].name
                            : "Built-in DI Library...";
                    ImGui::SetNextItemWidth(200.0f);
                    if (ImGui::BeginCombo("##sim_di_lib", di_prev)) {
                        for (std::size_t i = 0; i < di_presets.size(); ++i) {
                            const bool sel = (selected_di_preset_idx == static_cast<int>(i));
                            if (ImGui::Selectable(di_presets[i].name, sel)) {
                                selected_di_preset_idx = static_cast<int>(i);
                                const std::uint32_t sr = (status.sample_rate > 0) ? status.sample_rate : 48000;
                                dsp_engine.di_player().load_clip(
                                    tonegrid::dsp::generate_builtin_di_clip(di_presets[i].preset, sr));
                                dsp_engine.set_signal_source(tonegrid::dsp::SignalSource::DiFile);
                                loaded_wav_name = di_presets[i].name;
                            }
                        }
                        ImGui::EndCombo();
                    }

                    const auto di_stat = dsp_engine.di_player().status();
                    ImGui::BeginDisabled(!di_stat.has_clip);
                    if (!di_stat.playing) {
                        if (ImGui::Button("Play DI", ImVec2(76.0f, 26.0f))) {
                            dsp_engine.set_signal_source(tonegrid::dsp::SignalSource::DiFile);
                            if (!status.running) {
                                audio_io.start_duplex(selected_capture, selected_playback,
                                    kBufferOptions[static_cast<std::size_t>(selected_buffer_idx)], exclusive_mode);
                            }
                            dsp_engine.di_player().play();
                        }
                    } else {
                        if (ImGui::Button("Pause DI", ImVec2(76.0f, 26.0f))) dsp_engine.di_player().pause();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Stop##di", ImVec2(60.0f, 26.0f))) dsp_engine.di_player().stop();
                    ImGui::SameLine();
                    bool loop_en = di_stat.looping;
                    if (ImGui::Checkbox("Loop", &loop_en)) dsp_engine.di_player().set_looping(loop_en);
                    ImGui::SameLine();
                    float prog = (di_stat.total_frames > 0)
                                     ? static_cast<float>(di_stat.current_frame) / static_cast<float>(di_stat.total_frames)
                                     : 0.0f;
                    const double tot_s = (di_stat.clip_sample_rate > 0)
                                             ? static_cast<double>(di_stat.total_frames) / di_stat.clip_sample_rate
                                             : 0.0;
                    const double cur_s = (di_stat.clip_sample_rate > 0)
                                             ? static_cast<double>(di_stat.current_frame) / di_stat.clip_sample_rate
                                             : 0.0;
                    const std::string t_lbl = format_time_mmss(cur_s) + " / " + format_time_mmss(tot_s);
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::SliderFloat("##sim_seek", &prog, 0.0f, 1.0f, t_lbl.c_str())) {
                        dsp_engine.di_player().seek_normalized(prog);
                    }
                    ImGui::EndDisabled();

                    ImGui::Separator();

                    // Gain Staging & VU Meters
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("Gain Staging & Meters");
                    ImGui::PopFont();
                    float in_db = dsp_engine.input_gain_db();
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::SliderFloat("In Gain", &in_db, -24.0f, 24.0f, "%+.1f dB")) {
                        dsp_engine.set_input_gain_db(in_db);
                    }
                    ImGui::SameLine();
                    float out_db = dsp_engine.output_gain_db();
                    ImGui::SetNextItemWidth(180.0f);
                    if (ImGui::SliderFloat("Out Gain", &out_db, -24.0f, 24.0f, "%+.1f dB")) {
                        dsp_engine.set_output_gain_db(out_db);
                    }

                    const float mw = std::max(180.0f, ImGui::GetContentRegionAvail().x - 175.0f);
                    draw_vu_meter("INPUT", dsp_engine.input_meter(), fonts.mono, mw, 20.0f);
                    draw_vu_meter("OUTPUT", dsp_engine.output_meter(), fonts.mono, mw, 20.0f);

                    ImGui::Separator();

                    // Signal Chain: Multi-Pedal SPICE Pedalboard (Slot 1 -> 2 -> 3 -> 4) -> NAM -> IR -> Noise Gate
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("SPICE Pedalboard Chain (Pre-NAM)");
                    ImGui::PopFont();
                    ImGui::SameLine();
                    bool sp_b = dsp_engine.spice_bypass();
                    if (ImGui::Checkbox("Bypass All##sp", &sp_b)) dsp_engine.set_spice_bypass(sp_b);

                    // 4 serial pedal slots rendered horizontally with arrows
                    constexpr std::size_t kSlots = tonegrid::dsp::Engine::kMaxSpiceSlots;
                    const float avail_chain_w = ImGui::GetContentRegionAvail().x;
                    const float arrow_w = 14.0f;
                    const float slot_w = std::max(105.0f, (avail_chain_w - arrow_w * static_cast<float>(kSlots - 1) - 12.0f) / static_cast<float>(kSlots));
                    for (std::size_t s = 0; s < kSlots; ++s) {
                        if (s > 0) {
                            ImGui::SameLine(0.0f, 2.0f);
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 22.0f);
                            ImGui::TextDisabled("->");
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 22.0f);
                            ImGui::SameLine(0.0f, 2.0f);
                        }

                        const auto s_info = dsp_engine.spice_slot(s).info();
                        const bool s_byp = dsp_engine.spice_slot_bypass(s);
                        const bool s_sel = (active_chain_slot == s);

                        ImGui::PushID(static_cast<int>(s));
                        ImGui::PushStyleColor(ImGuiCol_ChildBg,
                            s_sel ? ImVec4(0.125f, 0.128f, 0.185f, 1.0f) : ImVec4(0.095f, 0.095f, 0.118f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Border,
                            s_sel ? ImVec4(0.388f, 0.400f, 0.945f, 1.0f) : ImVec4(0.165f, 0.165f, 0.200f, 1.0f));
                        ImGui::BeginChild("##pedal_slot", ImVec2(slot_w, 72.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                        {
                            // Header row: LED + Slot # + select click
                            ImDrawList* sdl = ImGui::GetWindowDrawList();
                            const ImVec2 lp = ImGui::GetCursorScreenPos();
                            const ImU32 led = (s_info.loaded && !s_byp && !sp_b)
                                                  ? tonegrid::ui::colors::kLedGreen
                                                  : (s_info.loaded ? tonegrid::ui::colors::kAmber : IM_COL32(64, 66, 78, 255));
                            sdl->AddCircleFilled(ImVec2(lp.x + 5.0f, lp.y + 8.0f), 4.0f, led, 10);
                            ImGui::Dummy(ImVec2(12.0f, 14.0f));
                            ImGui::SameLine(0.0f, 2.0f);

                            std::string short_title = s_info.loaded ? s_info.name : "Empty";
                            if (short_title.size() > 14) short_title = short_title.substr(0, 13) + "..";
                            if (ImGui::Selectable(short_title.c_str(), s_sel, ImGuiSelectableFlags_None, ImVec2(slot_w - 28.0f, 16.0f))) {
                                active_chain_slot = s;
                            }
                            if (s_info.loaded && ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Slot %zu: %s\nClick to show knobs", s + 1, s_info.name.c_str());
                            }

                            // Action row: ON/BYP + Preset + File + Clear
                            if (s_info.loaded) {
                                if (!s_byp) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.38f, 0.24f, 1.0f));
                                if (ImGui::SmallButton(s_byp ? "BYP" : "ON")) {
                                    dsp_engine.set_spice_slot_bypass(s, !s_byp);
                                }
                                if (!s_byp) ImGui::PopStyleColor();
                                ImGui::SameLine(0.0f, 3.0f);
                            }
                            if (ImGui::SmallButton("+##add")) {
                                ImGui::OpenPopup("##slot_preset_popup");
                            }
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load preset into Slot %zu", s + 1);
                            if (ImGui::BeginPopup("##slot_preset_popup")) {
                                for (const auto& preset_path : builtin_presets) {
                                    const std::string pname = wide_to_utf8(preset_path.stem().wstring());
                                    if (ImGui::MenuItem(pname.c_str())) {
                                        active_chain_slot = s;
                                        load_slot_from_file(s, preset_path);
                                    }
                                }
                                ImGui::Separator();
                                if (ImGui::MenuItem("Open .psim / .json...")) {
                                    const std::wstring p = open_file_dialog(
                                        hwnd,
                                        L"ToneGrid Project (*.psim;*.json)\0*.psim;*.json\0All Files (*.*)\0*.*\0",
                                        L"Load Circuit into Pedalboard Slot");
                                    if (!p.empty()) {
                                        active_chain_slot = s;
                                        load_slot_from_file(s, std::filesystem::path(p));
                                    }
                                }
                                ImGui::EndPopup();
                            }
                            if (s_info.loaded) {
                                ImGui::SameLine(0.0f, 3.0f);
                                if (ImGui::SmallButton("x##clr")) {
                                    dsp_engine.spice_slot(s).unload();
                                    slot_raw_jsons[s].clear();
                                }
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Unload Slot %zu", s + 1);
                            }
                        }
                        ImGui::EndChild();
                        ImGui::PopStyleColor(2);
                        ImGui::PopID();
                    }

                    // Active slot live rotary knobs
                    const auto active_slot_info = dsp_engine.spice_slot(active_chain_slot).info();
                    if (active_slot_info.loaded && !active_slot_info.pots.empty()) {
                        ImGui::TextDisabled("Slot %zu Controls: %s", active_chain_slot + 1, active_slot_info.name.c_str());
                        for (std::size_t p = 0; p < active_slot_info.pots.size(); ++p) {
                            if (p % 6 != 0) ImGui::SameLine(0.0f, 14.0f);
                            float pv = dsp_engine.spice_slot(active_chain_slot).pot_position(p);
                            const std::string kid = "sim_knob_s" + std::to_string(active_chain_slot) + "_" + active_slot_info.pots[p].id;
                            if (tonegrid::ui::draw_rotary_knob(
                                    kid.c_str(), active_slot_info.pots[p].label.c_str(),
                                    &pv, 0.0f, 1.0f, static_cast<float>(active_slot_info.pots[p].default_position),
                                    23.0f, "%.1f")) {
                                dsp_engine.spice_slot(active_chain_slot).set_pot_position(p, pv);
                            }
                        }
                    } else {
                        ImGui::TextDisabled("Click '+' on any slot above to chain up to 4 pedals (e.g. TS808 -> JCM800).");
                    }

                    ImGui::Separator();
                    bool nam_b = dsp_engine.nam_bypass();
                    if (ImGui::Checkbox("Bypass NAM", &nam_b)) dsp_engine.set_nam_bypass(nam_b);
                    ImGui::SameLine();
                    ImGui::TextDisabled(nam_info.loaded ? loaded_nam_name.c_str() : "(No .nam loaded)");

                    bool ir_b = dsp_engine.ir_bypass();
                    if (ImGui::Checkbox("Bypass IR ", &ir_b)) dsp_engine.set_ir_bypass(ir_b);
                    ImGui::SameLine();
                    const auto& builtin_irs = tonegrid::dsp::builtin_ir_presets();
                    const char* ir_prev =
                        (selected_builtin_ir_idx >= 0 &&
                         static_cast<std::size_t>(selected_builtin_ir_idx) < builtin_irs.size())
                            ? builtin_irs[static_cast<std::size_t>(selected_builtin_ir_idx)].name
                            : (ir_info.loaded ? loaded_ir_name.c_str() : "Built-in Cab IR...");
                    ImGui::SetNextItemWidth(220.0f);
                    if (ImGui::BeginCombo("##builtin_ir_combo", ir_prev)) {
                        for (std::size_t i = 0; i < builtin_irs.size(); ++i) {
                            const bool sel = (selected_builtin_ir_idx == static_cast<int>(i));
                            if (ImGui::Selectable(builtin_irs[i].name, sel)) {
                                selected_builtin_ir_idx = static_cast<int>(i);
                                const std::uint32_t sr =
                                    (status.sample_rate > 0) ? status.sample_rate : 48000U;
                                std::string ir_err;
                                auto samples = tonegrid::dsp::generate_builtin_ir_samples(
                                    builtin_irs[i].preset, sr);
                                if (dsp_engine.ir_convolver().load_impulse(std::move(samples), sr, ir_err)) {
                                    loaded_ir_name = builtin_irs[i].name;
                                    dsp_engine.set_ir_bypass(false);
                                    status_toast = "Loaded Cabinet IR: " + loaded_ir_name;
                                }
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s", builtin_irs[i].description);
                            }
                        }
                        ImGui::EndCombo();
                    }

                    // WAV Recorder & 24-bit Export bar
                    auto& rec = dsp_engine.wav_recorder();
                    const bool is_rec = rec.is_recording();
                    if (is_rec) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.18f, 0.18f, 1.0f));
                    if (ImGui::Button(is_rec ? "Stop REC" : "REC WAV", ImVec2(84.0f, 24.0f))) {
                        if (!is_rec) {
                            const double sr = (status.sample_rate > 0)
                                                  ? static_cast<double>(status.sample_rate)
                                                  : dsp_engine.config().sample_rate;
                            rec.start_recording(sr);
                            status_toast = "Recording processed rig output...";
                        } else {
                            rec.stop_recording();
                            status_toast = "Recorded " + format_time_mmss(rec.recorded_seconds()) + " of audio";
                        }
                    }
                    if (is_rec) ImGui::PopStyleColor();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(is_rec || rec.recorded_frames() == 0);
                    if (ImGui::Button("Export 24-bit WAV...", ImVec2(142.0f, 24.0f))) {
                        const std::wstring p = save_file_dialog(
                            hwnd, L"WAV Audio (*.wav)\0*.wav\0All Files (*.*)\0*.*\0", L"wav",
                            L"Export Recorded Rig Audio (24-bit WAV)");
                        if (!p.empty()) {
                            std::string werr;
                            if (rec.save_wav_24bit(std::filesystem::path(p), werr, true)) {
                                status_toast = "Exported WAV: " +
                                               wide_to_utf8(std::filesystem::path(p).filename().wstring());
                            } else {
                                status_toast = "WAV export failed: " + werr;
                            }
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::PushFont(fonts.mono);
                    if (is_rec) {
                        ImGui::TextColored(ImVec4(0.94f, 0.27f, 0.27f, 1.0f),
                            "REC %s", format_time_mmss(rec.recorded_seconds()).c_str());
                    } else if (rec.recorded_frames() > 0) {
                        ImGui::TextDisabled("Take: %s", format_time_mmss(rec.recorded_seconds()).c_str());
                    } else {
                        ImGui::TextDisabled("Ready");
                    }
                    ImGui::PopFont();

                    ImGui::Separator();

                    // End-of-Chain Studio Noise Gate (after SPICE Chain -> NAM -> IR)
                    auto& gate = dsp_engine.noise_gate();
                    bool gate_on = gate.enabled();
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("Noise Gate (End of Chain)");
                    ImGui::PopFont();
                    ImGui::SameLine(0.0f, 10.0f);
                    if (gate_on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.42f, 0.28f, 1.0f));
                    if (ImGui::SmallButton(gate_on ? "Gate: ON" : "Gate: OFF")) {
                        gate.set_enabled(!gate_on);
                    }
                    if (gate_on) ImGui::PopStyleColor();
                    ImGui::SameLine(0.0f, 8.0f);
                    if (gate_on) {
                        const bool g_open = gate.is_open();
                        const float g_db = gate.current_gain_db();
                        ImGui::PushFont(fonts.mono);
                        if (g_open) {
                            ImGui::TextColored(ImVec4(0.133f, 0.773f, 0.369f, 1.0f), "[OPEN %.1f dB]", g_db);
                        } else {
                            ImGui::TextColored(ImVec4(0.96f, 0.62f, 0.04f, 1.0f), "[CLOSED %.1f dB]", g_db);
                        }
                        ImGui::PopFont();
                    }

                    ImGui::BeginDisabled(!gate_on);
                    float g_thresh = gate.threshold_db();
                    ImGui::SetNextItemWidth(160.0f);
                    if (ImGui::SliderFloat("Thresh", &g_thresh, -80.0f, -10.0f, "%.0f dB")) {
                        gate.set_threshold_db(g_thresh);
                    }
                    ImGui::SameLine(0.0f, 10.0f);
                    float g_rel = gate.release_ms();
                    ImGui::SetNextItemWidth(140.0f);
                    if (ImGui::SliderFloat("Release", &g_rel, 10.0f, 300.0f, "%.0f ms")) {
                        gate.set_release_ms(g_rel);
                    }
                    float g_hold = gate.hold_ms();
                    ImGui::SetNextItemWidth(160.0f);
                    if (ImGui::SliderFloat("Hold", &g_hold, 0.0f, 200.0f, "%.0f ms")) {
                        gate.set_hold_ms(g_hold);
                    }
                    ImGui::SameLine(0.0f, 10.0f);
                    float g_atk = gate.attack_ms();
                    ImGui::SetNextItemWidth(140.0f);
                    if (ImGui::SliderFloat("Attack", &g_atk, 0.5f, 15.0f, "%.1f ms")) {
                        gate.set_attack_ms(g_atk);
                    }
                    ImGui::EndDisabled();
                }
                ImGui::EndChild();

                ImGui::SameLine(0.0f, 10.0f);

                // Right Studio Column: A/B Compare + Dual-Trace FFT + AI Circuit Debugger
                ImGui::BeginChild("##SimRightCol", ImVec2(col_w, body_h), ImGuiChildFlags_Borders);
                {
                    const double active_sr = (status.sample_rate > 0) ? static_cast<double>(status.sample_rate)
                                                                      : dsp_engine.config().sample_rate;
                    dsp_engine.spectrum_analyzer().compute_snapshot(active_sr, spectrum_snapshot);

                    // Compact Built-in Chromatic Guitar Tuner
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("Chromatic Tuner");
                    ImGui::PopFont();
                    ImGui::SameLine();
                    ImGui::Checkbox("Active##tuner", &tuner_enabled);
                    if (tuner_enabled) {
                        const auto tr = dsp_engine.tuner().analyze(active_sr);
                        ImGui::SameLine(0.0f, 12.0f);
                        ImGui::PushFont(fonts.mono);
                        const bool in_tune = tr.valid && std::fabs(tr.cents) <= 3.0f;
                        if (tr.valid) {
                            ImGui::TextColored(
                                in_tune ? ImVec4(0.133f, 0.773f, 0.369f, 1.0f) : ImVec4(0.96f, 0.72f, 0.14f, 1.0f),
                                "%-3s | %6.1f Hz | %+5.1f c%s",
                                tr.note_name.data(), tr.frequency_hz, tr.cents,
                                in_tune ? "  [IN TUNE]" : "");
                        } else {
                            ImGui::TextDisabled("--  |   0.0 Hz |  0.0 c  (Pluck a string)");
                        }
                        ImGui::PopFont();

                        // Visual cent-needle bar (-50c .. 0 .. +50c)
                        const ImVec2 tp = ImGui::GetCursorScreenPos();
                        const float tw = std::max(160.0f, ImGui::GetContentRegionAvail().x);
                        constexpr float th = 14.0f;
                        ImGui::Dummy(ImVec2(tw, th));
                        ImDrawList* t_dl = ImGui::GetWindowDrawList();
                        t_dl->AddRectFilled(tp, ImVec2(tp.x + tw, tp.y + th), IM_COL32(18, 18, 24, 255), 3.0f);
                        const float cx = tp.x + tw * 0.5f;
                        t_dl->AddLine(ImVec2(cx, tp.y), ImVec2(cx, tp.y + th), IM_COL32(34, 197, 94, 160), 2.0f);
                        if (tr.valid) {
                            const float norm = std::clamp(tr.cents / 50.0f, -1.0f, 1.0f);
                            const float nx = cx + norm * (tw * 0.46f);
                            const ImU32 ncol = in_tune ? tonegrid::ui::colors::kLedGreen
                                                       : tonegrid::ui::colors::kAmber;
                            t_dl->AddRectFilled(
                                ImVec2(nx - 3.0f, tp.y + 2.0f),
                                ImVec2(nx + 3.0f, tp.y + th - 2.0f),
                                ncol, 2.0f);
                        }
                        t_dl->AddRect(tp, ImVec2(tp.x + tw, tp.y + th), tonegrid::ui::colors::kBorder, 3.0f);
                    }
                    ImGui::Separator();

                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("A/B Comparison & Real-Time FFT Overlay");
                    ImGui::PopFont();
                    ImGui::SameLine();
                    bool ab_match = dsp_engine.ab_auto_level();
                    if (ImGui::Checkbox("Auto-Level Match##ab", &ab_match)) {
                        dsp_engine.set_ab_auto_level(ab_match);
                    }

                    const bool is_your = (dsp_engine.ab_mode() == tonegrid::dsp::AbMonitorMode::YourCircuit);
                    if (is_your) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.388f, 0.400f, 0.945f, 1.0f));
                    if (ImGui::Button("[A] Your Circuit", ImVec2(150.0f, 28.0f))) {
                        dsp_engine.set_ab_mode(tonegrid::dsp::AbMonitorMode::YourCircuit);
                    }
                    if (is_your) ImGui::PopStyleColor();

                    ImGui::SameLine();
                    ImGui::BeginDisabled(!dsp_engine.di_player().status().has_reference_clip);
                    if (!is_your) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.52f, 0.12f, 1.0f));
                    if (ImGui::Button("[B] Original Ref", ImVec2(150.0f, 28.0f))) {
                        dsp_engine.set_ab_mode(tonegrid::dsp::AbMonitorMode::ReferencePedal);
                    }
                    if (!is_your) ImGui::PopStyleColor();
                    ImGui::EndDisabled();

                    const auto* cur_di_ptr = dsp_engine.di_player().current_di_clip_ui();
                    if (ImGui::Button("Load Ref .wav...")) {
                        const std::wstring p = open_file_dialog(
                            hwnd, L"Reference WAV (*.wav)\0*.wav\0All Files (*.*)\0*.*\0", L"Select Reference Recording");
                        if (!p.empty()) {
                            asset_loader.request_ref_wav(p, wide_to_utf8(std::filesystem::path(p).filename().wstring()));
                        }
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(cur_di_ptr == nullptr);
                    if (ImGui::Button("Gen Ref: TS808") && cur_di_ptr != nullptr) {
                        dsp_engine.di_player().load_reference_clip(
                            tonegrid::dsp::generate_reference_pedal_clip(*cur_di_ptr, "Tube Screamer"));
                        loaded_ref_name = "Calibrated TS808";
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Gen Ref: Dist+") && cur_di_ptr != nullptr) {
                        dsp_engine.di_player().load_reference_clip(
                            tonegrid::dsp::generate_reference_pedal_clip(*cur_di_ptr, "Distortion"));
                        loaded_ref_name = "Calibrated Distortion+";
                    }
                    ImGui::EndDisabled();

                    tonegrid::ui::draw_fft_spectrum_overlay(spectrum_snapshot, 195.0f);

                    ImGui::Separator();
                    ImGui::PushFont(fonts.semibold);
                    ImGui::TextUnformatted("AI Circuit Debugger");
                    ImGui::PopFont();
                    if (ImGui::CollapsingHeader("LLM API Settings (Optional)")) {
                        ImGui::InputText("Endpoint", llm_endpoint_buf, sizeof(llm_endpoint_buf));
                        ImGui::InputText("Model", llm_model_buf, sizeof(llm_model_buf));
                        ImGui::InputText("API Key", llm_key_buf, sizeof(llm_key_buf), ImGuiInputTextFlags_Password);
                    }

                    ImGui::BeginDisabled(ai_debugger.is_busy());
                    if (ImGui::Button("Analyze Circuit & Tone", ImVec2(175.0f, 28.0f))) {
                        ai_debugger.start_analysis(
                            dsp_engine.spice_processor().netlist(),
                            loaded_spice_raw_json,
                            spectrum_snapshot,
                            llm_endpoint_buf, llm_model_buf, llm_key_buf);
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if (ImGui::Button("Copy Prompt", ImVec2(110.0f, 28.0f))) {
                        const std::string prompt = tonegrid::ui::AiCircuitDebugger::build_llm_prompt(
                            dsp_engine.spice_processor().netlist(), loaded_spice_raw_json, spectrum_snapshot);
                        ImGui::SetClipboardText(prompt.c_str());
                    }

                    ImGui::BeginChild("##SimAiOut", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
                    ImGui::TextWrapped("%s", ai_analysis_output.c_str());
                    ImGui::EndChild();
                }
                ImGui::EndChild();
            } else if (active_mode == WorkspaceMode::Lab) {
                tonegrid::ui::V2LabCallbacks lab_cb{};
                lab_cb.apply_netlist = [&](const tonegrid::dsp::spice::CircuitNetlist& mod_net, const std::string& toast) {
                    const double sr = (status.sample_rate > 0) ? static_cast<double>(status.sample_rate)
                                                               : dsp_engine.config().sample_rate;
                    tonegrid::dsp::spice::SpiceProcessor::PreparedCircuit prepared;
                    std::string err;
                    if (tonegrid::dsp::spice::SpiceProcessor::prepare_from_netlist(mod_net, sr, prepared, err)) {
                        dsp_engine.spice_slot(0).install_prepared(std::move(prepared));
                        status_toast = toast;
                    } else {
                        status_toast = "Mod Lab error: " + err;
                    }
                };
                lab_cb.save_text_file = [&](const std::string& content, const wchar_t* filter,
                                            const wchar_t* def_ext, const wchar_t* title_w, const std::string& kind) {
                    const std::wstring p = save_file_dialog(hwnd, filter, def_ext, title_w);
                    if (!p.empty()) {
                        std::ofstream ofs(std::filesystem::path(p), std::ios::binary | std::ios::trunc);
                        if (ofs.is_open()) {
                            ofs << content;
                            status_toast = "Exported " + kind + ": " +
                                           wide_to_utf8(std::filesystem::path(p).filename().wstring());
                        } else {
                            status_toast = "Failed to write " + kind;
                        }
                    }
                };
                lab_cb.trigger_beep = [&]() { dsp_engine.trigger_continuity_beep(); };

                tonegrid::ui::draw_v2_lab_workspace(
                    v2_lab_state,
                    dsp_engine,
                    active_project,
                    active_layout_netlist,
                    active_board,
                    status.sample_rate > 0 ? static_cast<double>(status.sample_rate) : dsp_engine.config().sample_rate,
                    fonts,
                    lab_cb);
            }
            ImGui::EndChild(); // ##WorkspaceBody
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
        ImGui::End();
        ImGui::PopStyleVar(3);

        // New Blank Preset Modal (create custom pedal or tube amp from scratch!)
        if (open_new_preset_modal) {
            ImGui::OpenPopup("New Blank Preset");
            open_new_preset_modal = false;
        }
        if (ImGui::BeginPopupModal("New Blank Preset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextDisabled("Start a new schematic from scratch. Drag Parts or Templates onto the sheet.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(340.0f);
            ImGui::InputText("Preset Name", preset_modal_name_buf, sizeof(preset_modal_name_buf));
            ImGui::SetNextItemWidth(340.0f);
            ImGui::InputText("Author", preset_modal_author_buf, sizeof(preset_modal_author_buf));
            ImGui::TextDisabled("Power Rail (VCC / B+):");
            if (ImGui::SmallButton("9V Pedal")) preset_modal_supply_v = 9.0f;
            ImGui::SameLine();
            if (ImGui::SmallButton("12V")) preset_modal_supply_v = 12.0f;
            ImGui::SameLine();
            if (ImGui::SmallButton("18V Headroom")) preset_modal_supply_v = 18.0f;
            ImGui::SameLine();
            if (ImGui::SmallButton("250V Tube B+")) preset_modal_supply_v = 250.0f;
            ImGui::SetNextItemWidth(140.0f);
            ImGui::InputFloat("Voltage (V)", &preset_modal_supply_v, 1.0f, 10.0f, "%.0f");
            preset_modal_supply_v = std::clamp(preset_modal_supply_v, 3.0f, 450.0f);
            ImGui::Spacing();
            if (ImGui::Button("Create Blank Sheet", ImVec2(160.0f, 28.0f))) {
                active_project = tonegrid::layout::PsimProject{};
                active_project.meta.name = preset_modal_name_buf[0] ? preset_modal_name_buf : "Custom Pedal";
                active_project.meta.author = preset_modal_author_buf[0] ? preset_modal_author_buf : "ToneGrid User";
                active_project.meta.supply_voltage = static_cast<double>(preset_modal_supply_v);
                strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
                strncpy_s(meta_author_buf, sizeof(meta_author_buf), active_project.meta.author.c_str(), _TRUNCATE);
                schematic_viewport.placements.clear();
                schematic_viewport.selected_component_id.clear();
                canvas_viewport.selected_component_id.clear();
                prop_synced_id.clear();
                selected_preset_idx = -1;
                active_mode = WorkspaceMode::Design;
                active_layout_netlist = tonegrid::layout::psim_to_layout_netlist(active_project);
                active_bom.clear();
                status_toast = "Created blank preset: " + active_project.meta.name;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90.0f, 28.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // Save Current Preset directly into User Library (%APPDATA%\ToneGrid\presets\)
        if (open_save_preset_modal) {
            ImGui::OpenPopup("Save Preset to Library");
            open_save_preset_modal = false;
        }
        if (ImGui::BeginPopupModal("Save Preset to Library", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextDisabled("Saves to %%APPDATA%%\\ToneGrid\\presets\\ so it works anywhere and persists across updates.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(340.0f);
            ImGui::InputText("Preset Name##sv", preset_modal_name_buf, sizeof(preset_modal_name_buf));
            ImGui::SetNextItemWidth(340.0f);
            ImGui::InputText("Author##sv", preset_modal_author_buf, sizeof(preset_modal_author_buf));
            ImGui::Spacing();
            if (ImGui::Button("Save to Library", ImVec2(140.0f, 28.0f))) {
                active_project.meta.name = preset_modal_name_buf[0] ? preset_modal_name_buf : "Custom Pedal";
                active_project.meta.author = preset_modal_author_buf[0] ? preset_modal_author_buf : "ToneGrid User";
                strncpy_s(meta_name_buf, sizeof(meta_name_buf), active_project.meta.name.c_str(), _TRUNCATE);
                strncpy_s(meta_author_buf, sizeof(meta_author_buf), active_project.meta.author.c_str(), _TRUNCATE);
                tonegrid::layout::sync_board_into_psim(active_project, active_board);
                const std::string payload = tonegrid::layout::serialize_psim_json(active_project);

                // Slugify filename cleanly
                std::string slug;
                for (char ch : active_project.meta.name) {
                    const unsigned char uc = static_cast<unsigned char>(ch);
                    if (std::isalnum(uc)) slug.push_back(static_cast<char>(std::tolower(uc)));
                    else if (ch == ' ' || ch == '-' || ch == '_') slug.push_back('_');
                }
                if (slug.empty()) slug = "custom_pedal";

                std::error_code ec;
                const std::filesystem::path user_dir = tonegrid::ui::get_user_presets_dir();
                std::filesystem::create_directories(user_dir, ec);
                const std::filesystem::path dest = user_dir / (slug + ".psim");
                std::ofstream ofs(dest, std::ios::binary);
                if (ofs.is_open()) {
                    ofs << payload;
                    ofs.close();
                    project_dirty = false;
                    clear_autosave_snapshot();
                    builtin_presets = scan_builtin_circuit_presets(resolved_assets_dir);
                    status_toast = "Saved to User Presets: " + slug + ".psim";
                } else {
                    status_toast = "Failed to save preset to library.";
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel##sv", ImVec2(90.0f, 28.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // AI Vision / LLM API Settings Modal
        if (open_ai_settings_modal) {
            ImGui::OpenPopup("AI Vision & LLM Settings");
            open_ai_settings_modal = false;
        }
        if (ImGui::BeginPopupModal("AI Vision & LLM Settings", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextDisabled("Configure Gemini or OpenAI-compatible Vision LLM API for Image-to-Schematic & Debugger.");
            ImGui::Spacing();
            if (ImGui::SmallButton("Preset: Gemini 2.5 Flash")) {
                strncpy_s(llm_endpoint_buf, sizeof(llm_endpoint_buf),
                    "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent", _TRUNCATE);
                strncpy_s(llm_model_buf, sizeof(llm_model_buf), "gemini-2.5-flash", _TRUNCATE);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Preset: OpenAI GPT-4o")) {
                strncpy_s(llm_endpoint_buf, sizeof(llm_endpoint_buf),
                    "https://api.openai.com/v1/chat/completions", _TRUNCATE);
                strncpy_s(llm_model_buf, sizeof(llm_model_buf), "gpt-4o", _TRUNCATE);
            }
            ImGui::Spacing();
            ImGui::SetNextItemWidth(460.0f);
            ImGui::InputText("Endpoint URL", llm_endpoint_buf, sizeof(llm_endpoint_buf));
            ImGui::SetNextItemWidth(460.0f);
            ImGui::InputText("Model Name", llm_model_buf, sizeof(llm_model_buf));
            ImGui::SetNextItemWidth(460.0f);
            ImGui::InputText("API Key", llm_key_buf, sizeof(llm_key_buf), ImGuiInputTextFlags_Password);
            ImGui::TextDisabled("API key is encrypted locally via Windows DPAPI and sent via x-goog-api-key / Bearer header.");
            ImGui::Spacing();
            if (ImGui::Button("Done", ImVec2(120.0f, 28.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // Unsaved Schematic Changes Exit Confirmation Modal
        if (open_unsaved_exit_modal) {
            ImGui::OpenPopup("Unsaved Schematic Changes");
            open_unsaved_exit_modal = false;
        }
        if (ImGui::BeginPopupModal("Unsaved Schematic Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("You have unsaved edits in '%s'.",
                active_project.meta.name.empty() ? "Untitled Pedal" : active_project.meta.name.c_str());
            ImGui::TextDisabled("Save your project before closing ToneGrid Studio?");
            ImGui::Spacing();
            if (ImGui::Button("Save & Exit", ImVec2(130.0f, 28.0f))) {
                const std::wstring p = save_file_dialog(
                    hwnd,
                    L"ToneGrid Project (*.psim)\0*.psim\0SPICE Netlist (*.json)\0*.json\0All Files (*.*)\0*.*\0",
                    L"psim",
                    L"Save Project Before Exit");
                if (!p.empty()) {
                    tonegrid::layout::sync_board_into_psim(active_project, active_board);
                    const std::filesystem::path out_path(p);
                    const bool as_v1 = (out_path.extension() == ".json");
                    const std::string payload = as_v1
                                                    ? tonegrid::layout::psim_to_spice_json(active_project)
                                                    : tonegrid::layout::serialize_psim_json(active_project);
                    std::ofstream ofs(out_path, std::ios::binary);
                    if (ofs.is_open()) {
                        ofs << payload;
                        ofs.close();
                        project_dirty = false;
                        clear_autosave_snapshot();
                        ImGui::CloseCurrentPopup();
                        g_allowImmediateDestroy = true;
                        DestroyWindow(hwnd);
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard & Exit", ImVec2(130.0f, 28.0f))) {
                project_dirty = false;
                clear_autosave_snapshot();
                ImGui::CloseCurrentPopup();
                g_allowImmediateDestroy = true;
                DestroyWindow(hwnd);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel##ex", ImVec2(95.0f, 28.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // About ToneGrid Studio Modal (single CMake version source of truth)
        if (open_about_modal) {
            ImGui::OpenPopup("About ToneGrid Studio");
            open_about_modal = false;
        }
        if (ImGui::BeginPopupModal("About ToneGrid Studio", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::PushFont(fonts.semibold);
            ImGui::Text("ToneGrid Studio v" TONEGRID_VERSION_STRING);
            ImGui::PopFont();
            ImGui::TextDisabled("Real-Time Guitar Pedal & Vacuum Tube SPICE Simulator + 1590B/1590BB Constructor");
            ImGui::Separator();
            ImGui::Text("Drag & Drop: Drop .psim, .json, .nam, .wav (DI or IR), or schematic images anywhere.");
            ImGui::TextDisabled("User Data: %%APPDATA%%\\ToneGrid  |  Logs & Crash Dumps: %%LOCALAPPDATA%%\\ToneGrid\\logs");
            ImGui::TextDisabled("Third-Party: Eigen 3.4 (MPL-2.0), NeuralAmpModelerCore, FFTConvolver, Dear ImGui, miniaudio");
            ImGui::Spacing();
            if (ImGui::Button("Open Logs Folder", ImVec2(145.0f, 28.0f))) {
                const auto ldir = tonegrid::ui::get_local_logs_dir();
                ShellExecuteW(hwnd, L"open", ldir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
            if (ImGui::Button("Close", ImVec2(95.0f, 28.0f))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        ImGui::Render();
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        const HRESULT hr = g_pSwapChain->Present(1, 0);
        g_swapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    // Persist session settings & encrypted API key to %APPDATA%\ToneGrid\settings.json
    {
        const auto& caps = audio_io.capture_devices();
        if (selected_capture >= 0 && static_cast<std::size_t>(selected_capture) < caps.size()) {
            app_settings.capture_device_name = caps[static_cast<std::size_t>(selected_capture)].name;
        }
        const auto& pbs = audio_io.playback_devices();
        if (selected_playback >= 0 && static_cast<std::size_t>(selected_playback) < pbs.size()) {
            app_settings.playback_device_name = pbs[static_cast<std::size_t>(selected_playback)].name;
        }
        app_settings.input_channel_mode = static_cast<int>(dsp_engine.input_channel_mode());
        app_settings.buffer_size_index = selected_buffer_idx;
        app_settings.exclusive_mode = exclusive_mode;
        app_settings.input_gain_db = dsp_engine.input_gain_db();
        app_settings.output_gain_db = dsp_engine.output_gain_db();
        app_settings.noise_gate_enabled = dsp_engine.noise_gate().enabled();
        app_settings.noise_gate_threshold_db = dsp_engine.noise_gate().threshold_db();
        app_settings.paper_mode = schematic_viewport.paper_mode;
        app_settings.stripboard_style =
            (stripboard_style == tonegrid::layout::StripboardStyle::Pedal1590BB) ? 2 : 1;
        if (preset_modal_author_buf[0] != '\0') {
            app_settings.default_author = preset_modal_author_buf;
        }
        app_settings.llm_endpoint = llm_endpoint_buf;
        app_settings.llm_model = llm_model_buf;
        app_settings.llm_api_key = llm_key_buf;

        if (IsWindow(hwnd)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(hwnd, &wp)) {
                app_settings.window_maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                app_settings.window_x = wp.rcNormalPosition.left;
                app_settings.window_y = wp.rcNormalPosition.top;
                app_settings.window_w = std::max<int>(1024, wp.rcNormalPosition.right - wp.rcNormalPosition.left);
                app_settings.window_h = std::max<int>(640, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
            }
        }
        (void)tonegrid::ui::save_app_settings(app_settings);
    }

    ai_debugger.cancel();
    image_importer.cancel();
    audio_io.shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanup_device_d3d();
    if (IsWindow(hwnd)) {
        g_allowImmediateDestroy = true;
        DestroyWindow(hwnd);
    }
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    tonegrid::ui::log_info("ToneGrid Studio shut down cleanly.");
    return 0;
}
