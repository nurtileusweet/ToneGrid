#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "tonegrid/dsp/spice/circuit_analyzer.hpp"
#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::dsp::spice {

struct ToneMatchConfig {
    std::vector<std::string> mutable_component_ids; // 1..6 component IDs allowed to change
    bool use_e24 = false;                           // E12 (default) or E24 standard series
    int max_rounds = 3;                             // Coordinate descent passes
    double sample_rate = 48000.0;
    std::vector<float> pot_positions;
};

struct ToneMatchResult {
    bool success = false;
    bool cancelled = false;
    std::string error;

    float initial_error_db = 0.0f;
    float final_error_db = 0.0f;
    int evaluations = 0;

    CircuitNetlist matched_netlist{};
    std::vector<ModDiffEntry> diffs;
};

// Runs discrete coordinate-descent optimization over E12/E24 component values and diode models
// to minimize log-frequency spectral difference between `base_netlist` and `target_ref_audio`
// when driven by `dry_di_audio`. Safe to run on a background worker thread.
[[nodiscard]] ToneMatchResult run_tone_matcher(
    const CircuitNetlist& base_netlist,
    const std::vector<float>& dry_di_audio,
    const std::vector<float>& target_ref_audio,
    const ToneMatchConfig& config,
    std::atomic<float>* out_progress_0_to_1 = nullptr,
    const std::atomic<bool>* cancel_flag = nullptr);

} // namespace tonegrid::dsp::spice
