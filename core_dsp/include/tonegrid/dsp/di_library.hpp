#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tonegrid/dsp/di_player.hpp"

namespace tonegrid::dsp {

enum class BuiltinDiPreset : std::uint8_t {
    SingleCoilClean = 0,
    HumbuckerCrunch = 1,
    DropDRiff = 2,
    BassGroove = 3,
};

struct BuiltinDiInfo {
    BuiltinDiPreset preset = BuiltinDiPreset::SingleCoilClean;
    const char* name = "";
    const char* description = "";
};

// Returns metadata for all built-in DI tracks.
[[nodiscard]] const std::vector<BuiltinDiInfo>& builtin_di_presets();

// Auto-levels a DI clip to target RMS (default -18 dBFS) with peak ceiling protection (-1 dBFS).
// Returns the linear gain factor applied.
float normalize_clip_rms(
    DiClip& clip,
    float target_rms_dbfs = -18.0f,
    float peak_ceiling_dbfs = -1.0f) noexcept;

// Generates a realistic physical-modeled DI track in memory (auto-leveled to -18 dBFS RMS).
[[nodiscard]] std::unique_ptr<DiClip> generate_builtin_di_clip(
    BuiltinDiPreset preset,
    std::uint32_t sample_rate = 48000);

// Generates a calibrated reference pedal recording from a DI clip (e.g., for A/B comparison).
[[nodiscard]] std::unique_ptr<DiClip> generate_reference_pedal_clip(
    const DiClip& dry_di,
    std::string_view pedal_style);

} // namespace tonegrid::dsp
