#include "theme.hpp"

#include <windows.h>

#include <string>

namespace tonegrid::ui {

namespace {

bool file_exists_utf8(const std::string& path) {
    if (path.empty()) return false;
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return false;
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    return GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
}

ImVec4 rgba_hex(unsigned int rgb, float alpha = 1.0f) {
    return ImVec4(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        alpha);
}

} // namespace

ThemeFonts load_tone3000_fonts(ImGuiIO& io, const char* assets_dir) {
    ThemeFonts fonts{};

    static ImVector<ImWchar> glyph_ranges;
    if (glyph_ranges.empty()) {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
        builder.AddChar(0x03A9); // Ω (Ohm)
        builder.AddChar(0x00B5); // µ (Micro)
        builder.AddChar(0x00D7); // × (Multiplication)
        builder.AddChar(0x00B0); // ° (Degree)
        builder.AddChar(0x2014); // — (Em dash)
        builder.BuildRanges(&glyph_ranges);
    }
    const ImWchar* ranges = glyph_ranges.Data;

    auto try_load = [&](const std::string& primary, const std::string& fallback, float size_px) -> ImFont* {
        if (!primary.empty() && file_exists_utf8(primary)) {
            return io.Fonts->AddFontFromFileTTF(primary.c_str(), size_px, nullptr, ranges);
        }
        if (!fallback.empty() && file_exists_utf8(fallback)) {
            return io.Fonts->AddFontFromFileTTF(fallback.c_str(), size_px, nullptr, ranges);
        }
        return nullptr;
    };

    const std::string base = (assets_dir != nullptr) ? (std::string(assets_dir) + "/fonts/") : std::string();

    fonts.regular = try_load(base + "Inter-Regular.ttf", "C:\\Windows\\Fonts\\segoeui.ttf", 16.5f);
    fonts.semibold = try_load(base + "Inter-SemiBold.ttf", "C:\\Windows\\Fonts\\seguisb.ttf", 16.5f);
    fonts.mono = try_load(base + "JetBrainsMono-Regular.ttf", "C:\\Windows\\Fonts\\consola.ttf", 14.5f);

    if (fonts.regular == nullptr) {
        fonts.regular = io.Fonts->AddFontDefault();
    }
    if (fonts.semibold == nullptr) {
        fonts.semibold = fonts.regular;
    }
    if (fonts.mono == nullptr) {
        fonts.mono = fonts.regular;
    }
    return fonts;
}

void apply_tone3000_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();

    // Geometry: crisp TONE3000 card rounding and 1px hairline borders
    s.WindowPadding = ImVec2(10.0f, 10.0f);
    s.FramePadding = ImVec2(10.0f, 6.0f);
    s.CellPadding = ImVec2(8.0f, 5.0f);
    s.ItemSpacing = ImVec2(8.0f, 7.0f);
    s.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    s.ScrollbarSize = 11.0f;
    s.GrabMinSize = 10.0f;

    s.WindowBorderSize = 1.0f;
    s.ChildBorderSize = 1.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    s.TabBorderSize = 0.0f;

    s.WindowRounding = 8.0f;
    s.ChildRounding = 8.0f;
    s.FrameRounding = 6.0f;
    s.PopupRounding = 8.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 6.0f;
    s.TabRounding = 6.0f;

    auto& c = s.Colors;
    c[ImGuiCol_Text]                 = rgba_hex(0xF3F4F6);
    c[ImGuiCol_TextDisabled]         = rgba_hex(0x8E8E9A);
    c[ImGuiCol_WindowBg]             = rgba_hex(0x0B0B0D);
    c[ImGuiCol_ChildBg]              = rgba_hex(0x141418);
    c[ImGuiCol_PopupBg]              = rgba_hex(0x16161C, 0.98f);
    c[ImGuiCol_Border]               = rgba_hex(0x2A2A33);
    c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);

    c[ImGuiCol_FrameBg]              = rgba_hex(0x1D1D24);
    c[ImGuiCol_FrameBgHovered]       = rgba_hex(0x252530);
    c[ImGuiCol_FrameBgActive]        = rgba_hex(0x2C2C3A);

    c[ImGuiCol_TitleBg]              = rgba_hex(0x0F0F13);
    c[ImGuiCol_TitleBgActive]        = rgba_hex(0x141418);
    c[ImGuiCol_TitleBgCollapsed]     = rgba_hex(0x0B0B0D);
    c[ImGuiCol_MenuBarBg]            = rgba_hex(0x141418);

    c[ImGuiCol_ScrollbarBg]          = rgba_hex(0x0E0E12);
    c[ImGuiCol_ScrollbarGrab]        = rgba_hex(0x2E2E3A);
    c[ImGuiCol_ScrollbarGrabHovered] = rgba_hex(0x3F3F50);
    c[ImGuiCol_ScrollbarGrabActive]  = rgba_hex(0x6366F1);

    c[ImGuiCol_CheckMark]            = rgba_hex(0x6366F1);
    c[ImGuiCol_SliderGrab]           = rgba_hex(0x6366F1);
    c[ImGuiCol_SliderGrabActive]     = rgba_hex(0x818CF8);

    c[ImGuiCol_Button]               = rgba_hex(0x1D1D24);
    c[ImGuiCol_ButtonHovered]        = rgba_hex(0x2A2A36);
    c[ImGuiCol_ButtonActive]         = rgba_hex(0x6366F1);

    c[ImGuiCol_Header]               = rgba_hex(0x232330);
    c[ImGuiCol_HeaderHovered]        = rgba_hex(0x2E2E40);
    c[ImGuiCol_HeaderActive]         = rgba_hex(0x6366F1, 0.75f);

    c[ImGuiCol_Separator]            = rgba_hex(0x2A2A33);
    c[ImGuiCol_SeparatorHovered]     = rgba_hex(0x6366F1, 0.75f);
    c[ImGuiCol_SeparatorActive]      = rgba_hex(0x6366F1);

    c[ImGuiCol_Tab]                  = rgba_hex(0x18181F);
    c[ImGuiCol_TabHovered]           = rgba_hex(0x282838);
    c[ImGuiCol_TabSelected]          = rgba_hex(0x6366F1);
    c[ImGuiCol_TabDimmed]            = rgba_hex(0x141418);
    c[ImGuiCol_TabDimmedSelected]    = rgba_hex(0x31336E);

    c[ImGuiCol_TableHeaderBg]        = rgba_hex(0x1A1A22);
    c[ImGuiCol_TableBorderStrong]    = rgba_hex(0x2A2A33);
    c[ImGuiCol_TableBorderLight]     = rgba_hex(0x22222B);
    c[ImGuiCol_TableRowBg]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt]        = rgba_hex(0x18181E, 0.65f);
}

} // namespace tonegrid::ui
