#include "tonegrid/layout/qr_code.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <sstream>

namespace tonegrid::layout {

namespace {

// GF(256) multiplication modulo 0x11D for QR Reed-Solomon ECC
std::uint8_t gf_mul(std::uint8_t a, std::uint8_t b) noexcept {
    std::uint8_t res = 0;
    for (int i = 0; i < 8; ++i) {
        if (b & 1U) res ^= a;
        const bool hi = (a & 0x80U) != 0;
        a = static_cast<std::uint8_t>(a << 1U);
        if (hi) a ^= 0x1DU;
        b >>= 1U;
    }
    return res;
}

// Version 2-L: 34 data codewords, 10 EC codewords (total 44 codewords)
std::array<std::uint8_t, 10> rs_encode_10(const std::array<std::uint8_t, 34>& data) noexcept {
    // Generator polynomial of degree 10 in GF(256): prod_{i=0..9}(x - alpha^i)
    static constexpr std::array<std::uint8_t, 10> kGen = {
        251, 67, 46, 61, 118, 70, 64, 94, 32, 45
    };
    std::array<std::uint8_t, 10> rem{};
    for (std::uint8_t d : data) {
        const std::uint8_t factor = static_cast<std::uint8_t>(d ^ rem[0]);
        for (std::size_t i = 0; i < 9; ++i) {
            rem[i] = static_cast<std::uint8_t>(rem[i + 1] ^ gf_mul(kGen[i], factor));
        }
        rem[9] = gf_mul(kGen[9], factor);
    }
    return rem;
}

} // namespace

QrMatrix encode_qr_v2(std::string_view payload) {
    constexpr int kSize = 25;
    QrMatrix qr{};
    qr.size = kSize;
    qr.modules.assign(static_cast<std::size_t>(kSize * kSize), 0);
    std::vector<std::uint8_t> is_func(static_cast<std::size_t>(kSize * kSize), 0);

    auto set_func = [&](int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= kSize || y >= kSize) return;
        const std::size_t idx = static_cast<std::size_t>(y * kSize + x);
        qr.modules[idx] = dark ? 1U : 0U;
        is_func[idx] = 1U;
    };

    auto draw_finder = [&](int ox, int oy) {
        for (int dy = -1; dy <= 7; ++dy) {
            for (int dx = -1; dx <= 7; ++dx) {
                const int x = ox + dx;
                const int y = oy + dy;
                if (x < 0 || y < 0 || x >= kSize || y >= kSize) continue;
                const int dist = std::max(std::abs(dx - 3), std::abs(dy - 3));
                const bool dark = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) && (dist != 2);
                set_func(x, y, dark);
            }
        }
    };

    // 1. Finder patterns + separators
    draw_finder(0, 0);
    draw_finder(kSize - 7, 0);
    draw_finder(0, kSize - 7);

    // 2. Alignment pattern at (18, 18) for Version 2
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int dist = std::max(std::abs(dx), std::abs(dy));
            set_func(18 + dx, 18 + dy, dist != 1);
        }
    }

    // 3. Timing patterns
    for (int i = 8; i < kSize - 8; ++i) {
        set_func(i, 6, (i % 2) == 0);
        set_func(6, i, (i % 2) == 0);
    }

    // 4. Reserve format information bits + dark module
    set_func(8, kSize - 8, true);
    for (int i = 0; i <= 8; ++i) {
        if (i != 6) {
            set_func(8, i, false);
            set_func(i, 8, false);
        }
    }
    for (int i = 0; i < 8; ++i) {
        set_func(kSize - 1 - i, 8, false);
    }
    for (int i = 0; i < 7; ++i) {
        set_func(8, kSize - 1 - i, false);
    }

    // 5. Encode payload into 34 data codewords (Byte mode = 0100, 8-bit length, max 32 bytes)
    const std::size_t len = std::min<std::size_t>(payload.size(), 32);
    std::vector<std::uint8_t> bits;
    bits.reserve(34 * 8);
    auto push_bits = [&](std::uint32_t val, int count) {
        for (int i = count - 1; i >= 0; --i) {
            bits.push_back(static_cast<std::uint8_t>((val >> i) & 1U));
        }
    };
    push_bits(0x4U, 4); // Byte mode
    push_bits(static_cast<std::uint32_t>(len), 8);
    for (std::size_t i = 0; i < len; ++i) {
        push_bits(static_cast<std::uint8_t>(payload[i]), 8);
    }
    push_bits(0U, std::min<int>(4, static_cast<int>(34 * 8 - bits.size())));
    while ((bits.size() % 8) != 0) bits.push_back(0);

    std::array<std::uint8_t, 34> data_cw{};
    std::size_t cw_idx = 0;
    for (std::size_t i = 0; i < bits.size() && cw_idx < 34; i += 8) {
        std::uint8_t b = 0;
        for (int k = 0; k < 8; ++k) b = static_cast<std::uint8_t>((b << 1U) | bits[i + static_cast<std::size_t>(k)]);
        data_cw[cw_idx++] = b;
    }
    const std::uint8_t pad_bytes[2] = {0xECU, 0x11U};
    int pad_i = 0;
    while (cw_idx < 34) {
        data_cw[cw_idx++] = pad_bytes[pad_i++ & 1];
    }

    const auto ec_cw = rs_encode_10(data_cw);
    std::array<std::uint8_t, 44> all_cw{};
    std::copy(data_cw.begin(), data_cw.end(), all_cw.begin());
    std::copy(ec_cw.begin(), ec_cw.end(), all_cw.begin() + 34);

    // 6. Place data & EC bits in standard zig-zag order with Mask 0 ((x + y) % 2 == 0)
    std::size_t bit_idx = 0;
    const std::size_t total_bits = all_cw.size() * 8;
    for (int right = kSize - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        const bool upward = (((right + 1) / 2) % 2) == 0;
        for (int vert = 0; vert < kSize; ++vert) {
            const int y = upward ? (kSize - 1 - vert) : vert;
            for (int dx = 0; dx < 2; ++dx) {
                const int x = right - dx;
                const std::size_t idx = static_cast<std::size_t>(y * kSize + x);
                if (is_func[idx]) continue;
                bool bit = false;
                if (bit_idx < total_bits) {
                    const std::uint8_t cw = all_cw[bit_idx / 8];
                    bit = ((cw >> (7 - (bit_idx % 8))) & 1U) != 0;
                    ++bit_idx;
                }
                // Apply Mask 0: invert if (x + y) % 2 == 0
                if (((x + y) % 2) == 0) bit = !bit;
                qr.modules[idx] = bit ? 1U : 0U;
            }
        }
    }

    // 7. Write Format Information for ECC Level L (01) + Mask 0 (000) -> 15-bit BCH + mask = 0x77C4
    constexpr std::uint16_t kFmtLMask0 = 0x77C4U;
    auto fmt_bit = [&](int i) { return ((kFmtLMask0 >> i) & 1U) != 0; };
    for (int i = 0; i <= 5; ++i) set_func(8, i, fmt_bit(i));
    set_func(8, 7, fmt_bit(6));
    set_func(8, 8, fmt_bit(7));
    set_func(7, 8, fmt_bit(8));
    for (int i = 9; i < 15; ++i) set_func(14 - i, 8, fmt_bit(i));
    for (int i = 0; i < 8; ++i) set_func(kSize - 1 - i, 8, fmt_bit(i));
    for (int i = 8; i < 15; ++i) set_func(8, kSize - 15 + i, fmt_bit(i));

    return qr;
}

std::string qr_to_svg_group(
    const QrMatrix& qr,
    double x_mm,
    double y_mm,
    double size_mm,
    const char* dark_color) {
    if (qr.size <= 0 || size_mm <= 0.0) return {};
    const int quiet = 2;
    const double cell = size_mm / static_cast<double>(qr.size + quiet * 2);

    auto f2 = [](double v) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        return std::string(buf);
    };

    std::ostringstream s;
    s << "  <g id=\"tonegrid-qr\">\n";
    s << "    <rect x=\"" << f2(x_mm) << "\" y=\"" << f2(y_mm)
      << "\" width=\"" << f2(size_mm) << "\" height=\"" << f2(size_mm)
      << "\" fill=\"#FFFFFF\" stroke=\"#D1D5DB\" stroke-width=\"0.2\"/>\n";
    for (int y = 0; y < qr.size; ++y) {
        for (int x = 0; x < qr.size; ++x) {
            if (qr.get(x, y)) {
                s << "    <rect x=\"" << f2(x_mm + (static_cast<double>(x + quiet)) * cell)
                  << "\" y=\"" << f2(y_mm + (static_cast<double>(y + quiet)) * cell)
                  << "\" width=\"" << f2(cell + 0.02) << "\" height=\"" << f2(cell + 0.02)
                  << "\" fill=\"" << dark_color << "\"/>\n";
            }
        }
    }
    s << "  </g>\n";
    return s.str();
}

} // namespace tonegrid::layout
