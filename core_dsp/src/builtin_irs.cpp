#include "tonegrid/dsp/builtin_irs.hpp"

#include <algorithm>
#include <cmath>

namespace tonegrid::dsp {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    static Biquad make_lowpass(double fs, double fc, double q) noexcept {
        const double w0 = 2.0 * kPi * std::clamp(fc, 20.0, fs * 0.45) / fs;
        const double alpha = std::sin(w0) / (2.0 * std::max(0.1, q));
        const double c = std::cos(w0);
        const double a0 = 1.0 + alpha;
        Biquad b{};
        b.b0 = ((1.0 - c) * 0.5) / a0;
        b.b1 = (1.0 - c) / a0;
        b.b2 = b.b0;
        b.a1 = (-2.0 * c) / a0;
        b.a2 = (1.0 - alpha) / a0;
        return b;
    }

    static Biquad make_highpass(double fs, double fc, double q) noexcept {
        const double w0 = 2.0 * kPi * std::clamp(fc, 20.0, fs * 0.45) / fs;
        const double alpha = std::sin(w0) / (2.0 * std::max(0.1, q));
        const double c = std::cos(w0);
        const double a0 = 1.0 + alpha;
        Biquad b{};
        b.b0 = ((1.0 + c) * 0.5) / a0;
        b.b1 = -(1.0 + c) / a0;
        b.b2 = b.b0;
        b.a1 = (-2.0 * c) / a0;
        b.a2 = (1.0 - alpha) / a0;
        return b;
    }

    static Biquad make_peaking(double fs, double fc, double q, double gain_db) noexcept {
        const double w0 = 2.0 * kPi * std::clamp(fc, 20.0, fs * 0.45) / fs;
        const double A = std::pow(10.0, gain_db / 40.0);
        const double alpha = std::sin(w0) / (2.0 * std::max(0.1, q));
        const double c = std::cos(w0);
        const double a0 = 1.0 + alpha / A;
        Biquad b{};
        b.b0 = (1.0 + alpha * A) / a0;
        b.b1 = (-2.0 * c) / a0;
        b.b2 = (1.0 - alpha * A) / a0;
        b.a1 = (-2.0 * c) / a0;
        b.a2 = (1.0 - alpha / A) / a0;
        return b;
    }

    [[nodiscard]] double process(double x) noexcept {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

} // namespace

const std::vector<BuiltinIrInfo>& builtin_ir_presets() {
    static const std::vector<BuiltinIrInfo> kPresets = {
        {BuiltinIrPreset::Marshall4x12V30, "4x12 British V30 (SM57)", "Tight rock/metal 4x12 closed-back cabinet"},
        {BuiltinIrPreset::Fender2x12Open, "2x12 American Open-Back", "Crisp clean & edge-of-breakup open-back combo"},
        {BuiltinIrPreset::Studio1x12Combo, "1x12 Studio Combo (Warm)", "Focused mid-forward 1x12 practice/studio cab"},
        {BuiltinIrPreset::Bass4x10Punch, "4x10 Bass Cabinet (Punch)", "Deep 55 Hz low-end bass cab with smooth top"},
    };
    return kPresets;
}

std::vector<float> generate_builtin_ir_samples(BuiltinIrPreset preset, std::uint32_t sample_rate) {
    const double fs = (sample_rate >= 8000) ? static_cast<double>(sample_rate) : 48000.0;
    const std::size_t len = static_cast<std::size_t>(std::llround(fs * 0.024)); // 24 ms cabinet IR

    std::vector<Biquad> chain;
    double early_delay_ms = 0.85;
    double early_gain = -0.18;
    double box_delay_ms = 2.3;
    double box_gain = 0.11;

    switch (preset) {
    case BuiltinIrPreset::Marshall4x12V30:
        chain.push_back(Biquad::make_highpass(fs, 85.0, 0.85));
        chain.push_back(Biquad::make_peaking(fs, 115.0, 2.2, 4.5));   // Closed-back thump
        chain.push_back(Biquad::make_peaking(fs, 420.0, 1.4, -3.5));  // Boxiness scoop
        chain.push_back(Biquad::make_peaking(fs, 2450.0, 1.8, 5.0));  // Vintage 30 upper-mid bite
        chain.push_back(Biquad::make_peaking(fs, 4200.0, 3.0, -4.0)); // Off-axis fizzy notch
        chain.push_back(Biquad::make_lowpass(fs, 5200.0, 0.85));      // 12" speaker cone roll-off
        chain.push_back(Biquad::make_lowpass(fs, 6400.0, 0.707));
        early_delay_ms = 0.65;
        early_gain = -0.16;
        box_delay_ms = 1.95;
        box_gain = 0.09;
        break;

    case BuiltinIrPreset::Fender2x12Open:
        chain.push_back(Biquad::make_highpass(fs, 75.0, 0.707));
        chain.push_back(Biquad::make_peaking(fs, 130.0, 1.5, 2.5));
        chain.push_back(Biquad::make_peaking(fs, 550.0, 1.2, -4.0));  // Classic blackface mid scoop
        chain.push_back(Biquad::make_peaking(fs, 3400.0, 1.4, 3.5));  // Sparkle / chime
        chain.push_back(Biquad::make_lowpass(fs, 6600.0, 0.75));
        chain.push_back(Biquad::make_lowpass(fs, 7800.0, 0.707));
        early_delay_ms = 1.15;
        early_gain = 0.14;
        box_delay_ms = 3.1;
        box_gain = -0.08;
        break;

    case BuiltinIrPreset::Studio1x12Combo:
        chain.push_back(Biquad::make_highpass(fs, 95.0, 0.8));
        chain.push_back(Biquad::make_peaking(fs, 180.0, 1.6, 3.0));
        chain.push_back(Biquad::make_peaking(fs, 1100.0, 1.5, 3.5));  // Warm vocal midrange
        chain.push_back(Biquad::make_peaking(fs, 3600.0, 2.0, -3.0));
        chain.push_back(Biquad::make_lowpass(fs, 4600.0, 0.8));
        chain.push_back(Biquad::make_lowpass(fs, 5600.0, 0.707));
        early_delay_ms = 0.90;
        early_gain = -0.14;
        box_delay_ms = 2.6;
        box_gain = 0.10;
        break;

    case BuiltinIrPreset::Bass4x10Punch:
        chain.push_back(Biquad::make_highpass(fs, 42.0, 0.85));
        chain.push_back(Biquad::make_peaking(fs, 68.0, 1.8, 4.5));    // Deep 4x10 sub punch
        chain.push_back(Biquad::make_peaking(fs, 320.0, 1.4, -2.5));
        chain.push_back(Biquad::make_peaking(fs, 1400.0, 1.6, 3.0));  // Finger/pick attack
        chain.push_back(Biquad::make_lowpass(fs, 3400.0, 0.75));
        chain.push_back(Biquad::make_lowpass(fs, 4500.0, 0.707));
        early_delay_ms = 0.80;
        early_gain = -0.12;
        box_delay_ms = 2.4;
        box_gain = 0.08;
        break;
    }

    const std::size_t d1 = std::min(len - 1, static_cast<std::size_t>(std::llround(fs * early_delay_ms * 0.001)));
    const std::size_t d2 = std::min(len - 1, static_cast<std::size_t>(std::llround(fs * box_delay_ms * 0.001)));

    std::vector<float> ir(len, 0.0f);
    for (std::size_t i = 0; i < len; ++i) {
        double x = (i == 0) ? 1.0 : 0.0;
        if (i == d1) x += early_gain;
        if (i == d2) x += box_gain;

        for (auto& bq : chain) {
            x = bq.process(x);
        }

        // Smooth fade-out over final 20% of IR window to eliminate truncation ringing
        const std::size_t fade_start = (len * 4) / 5;
        if (i >= fade_start) {
            const double t = static_cast<double>(i - fade_start) / static_cast<double>(len - fade_start);
            x *= 0.5 * (1.0 + std::cos(kPi * t));
        }
        ir[i] = static_cast<float>(x);
    }

    // Normalize L2 energy to ~0.85 so switching IRs keeps studio-consistent loudness
    double sum_sq = 0.0;
    for (float s : ir) sum_sq += static_cast<double>(s) * static_cast<double>(s);
    const double l2 = std::sqrt(sum_sq);
    if (l2 > 1.0e-6 && std::isfinite(l2)) {
        const float scale = static_cast<float>(0.85 / l2);
        for (float& s : ir) s *= scale;
    }
    return ir;
}

} // namespace tonegrid::dsp
