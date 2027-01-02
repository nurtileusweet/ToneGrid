#pragma once

#include <cstdint>
#include <vector>

namespace tonegrid::dsp {

enum class BuiltinIrPreset : std::uint8_t {
    Marshall4x12V30 = 0,
    Fender2x12Open = 1,
    Studio1x12Combo = 2,
    Bass4x10Punch = 3,
};

struct BuiltinIrInfo {
    BuiltinIrPreset preset = BuiltinIrPreset::Marshall4x12V30;
    const char* name = "";
    const char* description = "";
};

// Returns the built-in royalty-free guitar & bass cabinet IR presets.
[[nodiscard]] const std::vector<BuiltinIrInfo>& builtin_ir_presets();

// Synthesizes a clean, authentic cabinet impulse response (1024 samples at sample_rate)
// combining speaker cone low-pass roll-off, enclosure resonance, mic-placement comb filtering,
// and short cabinet room reflections.
[[nodiscard]] std::vector<float> generate_builtin_ir_samples(
    BuiltinIrPreset preset,
    std::uint32_t sample_rate = 48000);

} // namespace tonegrid::dsp
