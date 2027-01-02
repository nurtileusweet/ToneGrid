#include "win32_shell.hpp"

#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "app_platform.hpp"
#include "component_catalog.hpp"
#include "imgui_impl_win32.h"
#include "theme.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace tonegrid::ui {

Win32ShellState g_shell{};

int current_titlebar_height_px() noexcept {
    return static_cast<int>(std::lround(static_cast<float>(Win32ShellState::kBaseTitleBarHeightPx) * g_shell.dpi_scale));
}

void record_topbar_item() {
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    g_shell.topbar_interactive_rects.push_back(RECT{
        static_cast<LONG>(mn.x) - 2,
        static_cast<LONG>(mn.y) - 2,
        static_cast<LONG>(mx.x) + 2,
        static_cast<LONG>(mx.y) + 2,
    });
}

void create_render_target() {
    ID3D11Texture2D* back_buffer = nullptr;
    if (SUCCEEDED(g_shell.swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) && back_buffer != nullptr) {
        g_shell.d3d_device->CreateRenderTargetView(back_buffer, nullptr, &g_shell.main_rtv);
        back_buffer->Release();
    }
}

void cleanup_render_target() {
    if (g_shell.main_rtv != nullptr) {
        g_shell.main_rtv->Release();
        g_shell.main_rtv = nullptr;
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
        &g_shell.swap_chain, &g_shell.d3d_device, &feature_level, &g_shell.d3d_context);

    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, create_device_flags,
            feature_level_array, 2, D3D11_SDK_VERSION, &sd,
            &g_shell.swap_chain, &g_shell.d3d_device, &feature_level, &g_shell.d3d_context);
    }
    if (FAILED(res)) return false;

    create_render_target();
    return true;
}

void cleanup_device_d3d() {
    cleanup_render_target();
    if (g_shell.swap_chain != nullptr) { g_shell.swap_chain->Release(); g_shell.swap_chain = nullptr; }
    if (g_shell.d3d_context != nullptr) { g_shell.d3d_context->Release(); g_shell.d3d_context = nullptr; }
    if (g_shell.d3d_device != nullptr) { g_shell.d3d_device->Release(); g_shell.d3d_device = nullptr; }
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
            for (const RECT& r : g_shell.topbar_interactive_rects) {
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
        mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(1024.0f * g_shell.dpi_scale));
        mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(640.0f * g_shell.dpi_scale));
        return 0;
    }
    case WM_DPICHANGED: {
        const UINT new_dpi = HIWORD(wParam);
        if (new_dpi > 0) {
            g_shell.pending_dpi_scale = static_cast<float>(new_dpi) / 96.0f;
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
                g_shell.dropped_files.push_back(std::move(path));
            }
        }
        DragFinish(hDrop);
        return 0;
    }
    case WM_DEVICECHANGE: {
        g_shell.audio_devices_changed = true;
        g_shell.audio_devices_changed_tick = GetTickCount64();
        return 0;
    }
    case WM_CLOSE: {
        if (!g_shell.allow_immediate_destroy) {
            g_shell.close_requested = true;
            return 0;
        }
        break;
    }
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        g_shell.resize_width = LOWORD(lParam);
        g_shell.resize_height = HIWORD(lParam);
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

    dl->AddRectFilled(origin, p1, IM_COL32(18, 18, 24, 255), r);
    dl->AddRect(origin, p1, IM_COL32(58, 62, 82, 255), r, 0, 1.2f);

    for (int gy = 0; gy < 3; ++gy) {
        for (int gx = 0; gx < 3; ++gx) {
            const float x = origin.x + size * (0.24f + 0.26f * static_cast<float>(gx));
            const float y = origin.y + size * (0.24f + 0.26f * static_cast<float>(gy));
            dl->AddCircleFilled(ImVec2(x, y), std::max(1.0f, size * 0.035f), IM_COL32(62, 66, 88, 210), 8);
        }
    }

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
    scan_dir(get_user_presets_dir());
    std::sort(presets.begin(), presets.end(), [](const auto& a, const auto& b) {
        return a.stem().wstring() < b.stem().wstring();
    });
    return presets;
}

layout::LayoutNetlist circuit_to_layout_netlist(const dsp::spice::CircuitNetlist& src) {
    using namespace dsp::spice;
    layout::LayoutNetlist out;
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
        layout::LayoutComponentSpec spec;
        spec.id = c.id;
        spec.type = type_str(c.type);
        if (c.type == ComponentType::Diode) spec.value_label = c.diode.model;
        else if (c.type == ComponentType::OpAmp) spec.value_label = c.opamp.model;
        else if (c.type == ComponentType::Bjt) spec.value_label = c.bjt.model;
        else if (c.type == ComponentType::Jfet) spec.value_label = c.jfet.model;
        else if (c.type == ComponentType::Triode) spec.value_label = c.triode.model;
        else if (c.type == ComponentType::Potentiometer) {
            spec.value_label = format_engineering_value("Pot", c.value);
        } else {
            spec.value_label = format_engineering_value(spec.type, c.value);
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

void draw_vu_meter(
    const char* label,
    const dsp::MeterSnapshot& meter,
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

    const float rms_norm = std::clamp((meter.rms_dbfs + 60.0f) / 60.0f, 0.0f, 1.0f);
    const float peak_norm = std::clamp((meter.peak_dbfs + 60.0f) / 60.0f, 0.0f, 1.0f);
    constexpr int kSegments = 32;
    const float gap = 2.0f;
    const float seg_w = (size.x - 6.0f - gap * static_cast<float>(kSegments - 1)) /
                        static_cast<float>(kSegments);

    for (int i = 0; i < kSegments; ++i) {
        const float seg_frac = static_cast<float>(i + 1) / static_cast<float>(kSegments);
        const float x0 = p_min.x + 3.0f + static_cast<float>(i) * (seg_w + gap);
        const float x1 = x0 + seg_w;
        ImU32 lit_col = colors::kLedGreen;
        ImU32 dim_col = IM_COL32(20, 44, 30, 255);
        if (seg_frac > 0.90f) {
            lit_col = colors::kDanger;
            dim_col = IM_COL32(58, 22, 24, 255);
        } else if (seg_frac > 0.72f) {
            lit_col = colors::kAmber;
            dim_col = IM_COL32(58, 46, 18, 255);
        }
        const bool rms_lit = (rms_norm >= seg_frac - (0.5f / static_cast<float>(kSegments)));
        const bool peak_lit = (peak_norm > 0.0f &&
                               std::abs(peak_norm - seg_frac) <= (1.0f / static_cast<float>(kSegments)));
        ImU32 col = rms_lit ? lit_col : (peak_lit ? IM_COL32(243, 244, 246, 255) : dim_col);
        dl->AddRectFilled(ImVec2(x0, p_min.y + 3.0f), ImVec2(x1, p_max.y - 3.0f), col, 1.5f);
    }
    dl->AddRect(p_min, p_max, colors::kBorder, 4.0f);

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

} // namespace tonegrid::ui
