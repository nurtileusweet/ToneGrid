#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::dsp::spice {

struct DiodePreset {
    const char* name;
    double saturation_current;
    double ideality_factor;
};

inline constexpr std::array<DiodePreset, 6> kDiodePresets{{
    {"1N4148", 2.52e-9, 1.752},
    {"1N914", 2.68e-9, 1.836},
    {"1N34A (Ge)", 2.6e-6, 1.30},
    {"BAT41 (Schottky)", 1.0e-7, 1.05},
    {"Red LED", 1.0e-18, 2.00},
    {"Green LED", 1.0e-20, 2.10},
}};

// Steps a resistance (Ohms) or capacitance (Farads) up/down along the standard E12 or E24 decade series.
[[nodiscard]] double step_standard_value(
    double current_value,
    int steps_delta,
    bool use_e24 = false,
    double min_val = 1.0e-12,
    double max_val = 1.0e7) noexcept;

// Finds the nearest E12/E24 standard value to `val`.
[[nodiscard]] double snap_to_standard_value(double val, bool use_e24 = false) noexcept;

// Formats a resistance/capacitance value into a clean string ("4.7k", "47n", "100u", "220p").
[[nodiscard]] std::string format_compact_value(ComponentType type, double val);

struct ToleranceConfig {
    double resistor_pct = 5.0;   // e.g. 1.0 or 5.0
    double capacitor_pct = 10.0; // e.g. 10.0 or 20.0
    double active_pct = 20.0;    // BJT hFE / JFET Idss / Diode Is variance
};

// Returns a copy of `base` with deterministic pseudo-random real-world component tolerances applied.
[[nodiscard]] CircuitNetlist apply_component_tolerances(
    const CircuitNetlist& base,
    const ToleranceConfig& cfg,
    std::uint32_t seed);

struct ModDiffEntry {
    std::string component_id;
    std::string from_desc;
    std::string to_desc;
};

// Computes a human-readable solder diff between two netlist snapshots (Mod A vs Mod B).
[[nodiscard]] std::vector<ModDiffEntry> diff_netlists(
    const CircuitNetlist& base_a,
    const CircuitNetlist& mod_b);

struct BodePoint {
    float freq_hz = 0.0f;
    float mag_db = 0.0f;
    float phase_deg = 0.0f;
};

struct TransferPoint {
    float v_in = 0.0f;
    float v_out = 0.0f;
};

struct CircuitAnalysisResult {
    bool valid = false;
    std::string error;

    std::vector<BodePoint> bode;         // 20 Hz .. 20 kHz
    std::vector<TransferPoint> transfer; // -1.0V .. +1.0V -> Vout

    // Harmonics of 1 kHz test sine (0.35 Vpk): H1 (dBV), H2..H5 (dBc relative to H1)
    std::array<float, 5> harmonics_db{}; // [0]=H1 dB, [1]=H2 dBc, ..., [4]=H5 dBc
    float thd_percent = 0.0f;
    float even_odd_ratio = 1.0f;         // >1 = tube-like even harmonics, <1 = diode-like odd harmonics
};

// Runs a complete off-thread Bode (Mag/Phase), Transfer Curve, and Harmonic (H1..H5) analysis
// on an isolated CircuitSolver copy (safe to call from any background or UI thread).
[[nodiscard]] CircuitAnalysisResult analyze_circuit(
    const CircuitNetlist& netlist,
    const std::vector<float>& pot_positions,
    double sample_rate = 48000.0,
    double battery_volts = 9.0,
    double sag_ohms = 0.0,
    const std::atomic<bool>* cancel_flag = nullptr);

} // namespace tonegrid::dsp::spice
