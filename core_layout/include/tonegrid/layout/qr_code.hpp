#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tonegrid::layout {

struct QrMatrix {
    int size = 0; // 25 for Version 2 QR
    std::vector<std::uint8_t> modules; // 1 = dark, 0 = light

    [[nodiscard]] bool get(int x, int y) const noexcept {
        if (x < 0 || y < 0 || x >= size || y >= size) return false;
        return modules[static_cast<std::size_t>(y * size + x)] != 0;
    }
};

// Generates a standards-compliant Version 2 (25x25) QR Code (Byte mode, ECC Level L, up to 32 bytes).
[[nodiscard]] QrMatrix encode_qr_v2(std::string_view payload);

// Renders the QR matrix as compact SVG <rect> elements at (x_mm, y_mm) with total width/height = size_mm.
[[nodiscard]] std::string qr_to_svg_group(
    const QrMatrix& qr,
    double x_mm,
    double y_mm,
    double size_mm,
    const char* dark_color = "#111827");

} // namespace tonegrid::layout
