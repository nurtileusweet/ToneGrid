#include "tonegrid/dsp/spice/tone_matcher.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "tonegrid/dsp/spice/circuit_solver.hpp"

namespace tonegrid::dsp::spice {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kBandCount = 16;

// 16 log-spaced guitar evaluation frequencies (70 Hz .. 7.5 kHz)
constexpr std::array<double, kBandCount> kBandFreqs = {
    75.0, 105.0, 145.0, 200.0, 275.0, 380.0, 520.0, 720.0,
    980.0, 1350.0, 1850.0, 2550.0, 3500.0, 4800.0, 6200.0, 7600.0
};

using BandProfile = std::array<double, kBandCount>;

BandProfile compute_band_profile(const std::vector<float>& audio, double sr) {
    BandProfile profile{};
    if (audio.empty() || !(sr > 0.0)) {
        return profile;
    }
    const std::size_t n = std::min<std::size_t>(audio.size(), 8192);
    // Compute RMS for level-invariant spectral shape comparison
    double sum_sq = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double s = static_cast<double>(audio[i]);
        sum_sq += s * s;
    }
    const double inv_rms = 1.0 / std::max(1.0e-5, std::sqrt(sum_sq / static_cast<double>(n)));

    // Goertzel-style coherent band energies on Hann-windowed buffer
    for (std::size_t b = 0; b < kBandCount; ++b) {
        const double w = 2.0 * kPi * kBandFreqs[b] / sr;
        const double coeff = 2.0 * std::cos(w);
        double q0 = 0.0, q1 = 0.0, q2 = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const double win = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n)));
            const double x = static_cast<double>(audio[i]) * inv_rms * win;
            q0 = coeff * q1 - q2 + x;
            q2 = q1;
            q1 = q0;
        }
        const double power = std::max(1.0e-10, q1 * q1 + q2 * q2 - q1 * q2 * coeff);
        profile[b] = 10.0 * std::log10(power / static_cast<double>(n));
    }
    return profile;
}

double profile_rmse_db(const BandProfile& a, const BandProfile& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < kBandCount; ++i) {
        const double d = a[i] - b[i];
        sum += d * d;
    }
    return std::sqrt(sum / static_cast<double>(kBandCount));
}

bool evaluate_netlist(
    const CircuitNetlist& netlist,
    const std::vector<float>& pot_positions,
    const std::vector<float>& dry_in,
    double sr,
    const BandProfile& target_profile,
    double& out_error_db) {
    CircuitSolver solver;
    std::string err;
    if (!solver.build(netlist, sr, err)) {
        return false;
    }
    for (std::size_t i = 0; i < std::min(pot_positions.size(), solver.potentiometer_count()); ++i) {
        solver.set_pot_position(i, static_cast<double>(pot_positions[i]));
    }
    const double dc_off = solver.node_voltage(netlist.output_node);

    const std::size_t n = std::min<std::size_t>(dry_in.size(), 8192);
    std::vector<float> out(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const double y = solver.process_sample(static_cast<double>(dry_in[i])) - dc_off;
        out[i] = std::isfinite(y) ? static_cast<float>(y) : 0.0f;
    }
    const BandProfile prof = compute_band_profile(out, sr);
    out_error_db = profile_rmse_db(prof, target_profile);
    return std::isfinite(out_error_db);
}

} // namespace

ToneMatchResult run_tone_matcher(
    const CircuitNetlist& base_netlist,
    const std::vector<float>& dry_di_audio,
    const std::vector<float>& target_ref_audio,
    const ToneMatchConfig& config,
    std::atomic<float>* out_progress_0_to_1,
    const std::atomic<bool>* cancel_flag) {
    ToneMatchResult res{};
    if (out_progress_0_to_1) out_progress_0_to_1->store(0.0f, std::memory_order_relaxed);

    if (config.mutable_component_ids.empty()) {
        res.error = "Select at least 1 component to optimize.";
        return res;
    }
    if (dry_di_audio.size() < 512 || target_ref_audio.size() < 512) {
        res.error = "Load or synthesize a DI & Reference signal first.";
        return res;
    }

    const double sr = (config.sample_rate > 0.0) ? config.sample_rate : 48000.0;
    const BandProfile target_profile = compute_band_profile(target_ref_audio, sr);

    // Resolve mutable component indices
    std::vector<std::size_t> comp_indices;
    for (const auto& id : config.mutable_component_ids) {
        for (std::size_t i = 0; i < base_netlist.components.size(); ++i) {
            const auto& c = base_netlist.components[i];
            if (c.id == id &&
                (c.type == ComponentType::Resistor || c.type == ComponentType::Capacitor ||
                 c.type == ComponentType::Diode)) {
                comp_indices.push_back(i);
                break;
            }
        }
    }
    if (comp_indices.empty()) {
        res.error = "No optimizable R / C / Diode components matched selection.";
        return res;
    }

    CircuitNetlist best_net = base_netlist;
    double best_err = 1.0e9;
    if (!evaluate_netlist(best_net, config.pot_positions, dry_di_audio, sr, target_profile, best_err)) {
        res.error = "Failed to build base SPICE circuit for optimization.";
        return res;
    }
    res.initial_error_db = static_cast<float>(best_err);
    res.evaluations = 1;

    const int rounds = std::clamp(config.max_rounds, 1, 5);
    const std::array<int, 8> step_offsets = {-6, -3, -2, -1, +1, +2, +3, +6};
    const int total_steps = std::max(1, rounds * static_cast<int>(comp_indices.size()) * 6);
    int done_steps = 0;

    for (int round = 0; round < rounds; ++round) {
        bool improved_this_round = false;
        for (const std::size_t ci : comp_indices) {
            if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) {
                res.cancelled = true;
                res.matched_netlist = best_net;
                res.final_error_db = static_cast<float>(best_err);
                res.diffs = diff_netlists(base_netlist, best_net);
                return res;
            }

            const auto type = best_net.components[ci].type;
            if (type == ComponentType::Resistor || type == ComponentType::Capacitor) {
                const double cur_val = best_net.components[ci].value;
                const double min_v = (type == ComponentType::Capacitor) ? 10.0e-12 : 47.0;
                const double max_v = (type == ComponentType::Capacitor) ? 470.0e-6 : 4.7e6;

                double best_val = cur_val;
                for (int delta : step_offsets) {
                    if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) break;
                    const double cand_val = step_standard_value(cur_val, delta, config.use_e24, min_v, max_v);
                    if (std::fabs(cand_val - cur_val) / std::max(1.0e-15, cur_val) < 0.01) continue;

                    CircuitNetlist cand = best_net;
                    cand.components[ci].value = cand_val;
                    double err_db = 1.0e9;
                    ++res.evaluations;
                    if (evaluate_netlist(cand, config.pot_positions, dry_di_audio, sr, target_profile, err_db) &&
                        err_db < best_err - 0.02) {
                        best_err = err_db;
                        best_val = cand_val;
                        improved_this_round = true;
                    }
                    ++done_steps;
                    if (out_progress_0_to_1) {
                        out_progress_0_to_1->store(
                            std::clamp(static_cast<float>(done_steps) / static_cast<float>(total_steps), 0.0f, 0.99f),
                            std::memory_order_relaxed);
                    }
                }
                best_net.components[ci].value = best_val;
            } else if (type == ComponentType::Diode) {
                DiodeParams best_diode = best_net.components[ci].diode;
                for (const auto& preset : kDiodePresets) {
                    if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) break;
                    CircuitNetlist cand = best_net;
                    cand.components[ci].diode.model = preset.name;
                    cand.components[ci].diode.saturation_current = preset.saturation_current;
                    cand.components[ci].diode.ideality_factor = preset.ideality_factor;
                    double err_db = 1.0e9;
                    ++res.evaluations;
                    if (evaluate_netlist(cand, config.pot_positions, dry_di_audio, sr, target_profile, err_db) &&
                        err_db < best_err - 0.02) {
                        best_err = err_db;
                        best_diode = cand.components[ci].diode;
                        improved_this_round = true;
                    }
                    ++done_steps;
                    if (out_progress_0_to_1) {
                        out_progress_0_to_1->store(
                            std::clamp(static_cast<float>(done_steps) / static_cast<float>(total_steps), 0.0f, 0.99f),
                            std::memory_order_relaxed);
                    }
                }
                best_net.components[ci].diode = best_diode;
            }
        }
        if (!improved_this_round) {
            break;
        }
    }

    if (out_progress_0_to_1) out_progress_0_to_1->store(1.0f, std::memory_order_relaxed);
    res.success = true;
    res.final_error_db = static_cast<float>(best_err);
    res.matched_netlist = std::move(best_net);
    res.diffs = diff_netlists(base_netlist, res.matched_netlist);
    return res;
}

} // namespace tonegrid::dsp::spice
