#include "tonegrid/dsp/spice/circuit_analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

#include "tonegrid/dsp/spice/circuit_solver.hpp"

namespace tonegrid::dsp::spice {

namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr std::array<double, 12> kE12 = {
    1.0, 1.2, 1.5, 1.8, 2.2, 2.7, 3.3, 3.9, 4.7, 5.6, 6.8, 8.2
};

constexpr std::array<double, 24> kE24 = {
    1.0, 1.1, 1.2, 1.3, 1.5, 1.6, 1.8, 2.0, 2.2, 2.4, 2.7, 3.0,
    3.3, 3.6, 3.9, 4.3, 4.7, 5.1, 5.6, 6.2, 6.8, 7.5, 8.2, 9.1
};

} // namespace

double snap_to_standard_value(double val, bool use_e24) noexcept {
    if (!(val > 0.0) || !std::isfinite(val)) {
        return 1000.0;
    }
    const double exp10 = std::floor(std::log10(val));
    const double decade = std::pow(10.0, exp10);
    const double mantissa = val / decade;

    const double* series = use_e24 ? kE24.data() : kE12.data();
    const std::size_t count = use_e24 ? kE24.size() : kE12.size();

    double best = series[0] * decade;
    double best_dist = std::fabs(mantissa - series[0]);
    for (std::size_t i = 1; i < count; ++i) {
        const double d = std::fabs(mantissa - series[i]);
        if (d < best_dist) {
            best_dist = d;
            best = series[i] * decade;
        }
    }
    if (std::fabs(mantissa - 10.0) < best_dist) {
        best = 10.0 * decade;
    }
    return best;
}

double step_standard_value(
    double current_value,
    int steps_delta,
    bool use_e24,
    double min_val,
    double max_val) noexcept {
    if (!(current_value > 0.0) || !std::isfinite(current_value)) {
        return std::clamp(1000.0, min_val, max_val);
    }
    const double* series = use_e24 ? kE24.data() : kE12.data();
    const int count = static_cast<int>(use_e24 ? kE24.size() : kE12.size());

    int exp10 = static_cast<int>(std::floor(std::log10(current_value)));
    double decade = std::pow(10.0, static_cast<double>(exp10));
    double mantissa = current_value / decade;

    int best_idx = 0;
    double best_dist = std::fabs(mantissa - series[0]);
    for (int i = 1; i < count; ++i) {
        const double d = std::fabs(mantissa - series[i]);
        if (d < best_dist) {
            best_dist = d;
            best_idx = i;
        }
    }
    if (std::fabs(mantissa - 10.0) < best_dist) {
        best_idx = 0;
        ++exp10;
    }

    int linear_idx = exp10 * count + best_idx + steps_delta;
    int new_exp = static_cast<int>(std::floor(static_cast<double>(linear_idx) / static_cast<double>(count)));
    int new_sub = linear_idx - new_exp * count;
    if (new_sub < 0) {
        new_sub += count;
        --new_exp;
    }
    const double result = series[new_sub] * std::pow(10.0, static_cast<double>(new_exp));
    return std::clamp(result, min_val, max_val);
}

std::string format_compact_value(ComponentType type, double val) {
    char buf[48]{};
    if (type == ComponentType::Capacitor) {
        if (val >= 1.0e-6) {
            std::snprintf(buf, sizeof(buf), "%.3guF", val * 1.0e6);
        } else if (val >= 1.0e-9) {
            std::snprintf(buf, sizeof(buf), "%.3gnF", val * 1.0e9);
        } else {
            std::snprintf(buf, sizeof(buf), "%.3gpF", val * 1.0e12);
        }
    } else {
        if (val >= 1.0e6) {
            std::snprintf(buf, sizeof(buf), "%.3gM", val * 1.0e-6);
        } else if (val >= 1.0e3) {
            std::snprintf(buf, sizeof(buf), "%.3gk", val * 1.0e-3);
        } else {
            std::snprintf(buf, sizeof(buf), "%.3gR", val);
        }
    }
    return std::string(buf);
}

CircuitNetlist apply_component_tolerances(
    const CircuitNetlist& base,
    const ToleranceConfig& cfg,
    std::uint32_t seed) {
    CircuitNetlist out = base;
    std::mt19937 rng(seed);
    std::normal_distribution<double> norm(0.0, 0.5); // ~95% within +-1.0 * tolerance

    auto jitter = [&](double pct) {
        const double frac = std::clamp(norm(rng), -1.0, 1.0) * (std::max(0.0, pct) * 0.01);
        return std::max(0.1, 1.0 + frac);
    };

    for (auto& c : out.components) {
        switch (c.type) {
        case ComponentType::Resistor:
        case ComponentType::Potentiometer:
            c.value *= jitter(cfg.resistor_pct);
            break;
        case ComponentType::Capacitor:
            c.value *= jitter(cfg.capacitor_pct);
            break;
        case ComponentType::Bjt:
            c.bjt.beta_f = std::max(20.0, c.bjt.beta_f * jitter(cfg.active_pct));
            break;
        case ComponentType::Jfet:
            c.jfet.idss = std::max(1.0e-4, c.jfet.idss * jitter(cfg.active_pct));
            c.jfet.pinch_off_voltage *= jitter(cfg.active_pct * 0.5);
            break;
        case ComponentType::Diode:
            c.diode.saturation_current = std::max(1.0e-22, c.diode.saturation_current * jitter(cfg.active_pct));
            break;
        default:
            break;
        }
    }
    return out;
}

std::vector<ModDiffEntry> diff_netlists(
    const CircuitNetlist& base_a,
    const CircuitNetlist& mod_b) {
    std::vector<ModDiffEntry> diffs;
    const std::size_t n = std::min(base_a.components.size(), mod_b.components.size());
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = base_a.components[i];
        const auto& b = mod_b.components[i];
        if (a.id != b.id || a.type != b.type) {
            continue;
        }
        if (a.type == ComponentType::Resistor || a.type == ComponentType::Capacitor ||
            a.type == ComponentType::Potentiometer) {
            const double rel = std::fabs(a.value - b.value) / std::max(1.0e-15, std::fabs(a.value));
            if (rel > 0.005) {
                diffs.push_back(ModDiffEntry{
                    .component_id = a.id,
                    .from_desc = format_compact_value(a.type, a.value),
                    .to_desc = format_compact_value(b.type, b.value),
                });
            }
        } else if (a.type == ComponentType::Diode) {
            if (a.diode.model != b.diode.model ||
                std::fabs(a.diode.saturation_current - b.diode.saturation_current) > 1.0e-22) {
                diffs.push_back(ModDiffEntry{
                    .component_id = a.id,
                    .from_desc = a.diode.model,
                    .to_desc = b.diode.model,
                });
            }
        } else if (a.type == ComponentType::Bjt) {
            if (a.bjt.model != b.bjt.model || std::fabs(a.bjt.beta_f - b.bjt.beta_f) > 2.0) {
                diffs.push_back(ModDiffEntry{
                    .component_id = a.id,
                    .from_desc = a.bjt.model + " (hFE=" + std::to_string(static_cast<int>(a.bjt.beta_f)) + ")",
                    .to_desc = b.bjt.model + " (hFE=" + std::to_string(static_cast<int>(b.bjt.beta_f)) + ")",
                });
            }
        }
    }
    return diffs;
}

CircuitAnalysisResult analyze_circuit(
    const CircuitNetlist& netlist,
    const std::vector<float>& pot_positions,
    double sample_rate,
    double battery_volts,
    double sag_ohms,
    const std::atomic<bool>* cancel_flag) {
    CircuitAnalysisResult res{};
    const double base_sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
    const bool has_nl = std::any_of(
        netlist.components.begin(), netlist.components.end(),
        [](const Component& c) {
            return c.type == ComponentType::Diode || c.type == ComponentType::OpAmp ||
                   c.type == ComponentType::Bjt || c.type == ComponentType::Jfet ||
                   c.type == ComponentType::Triode;
        });
    // Match SpiceProcessor's 2x oversampling on nonlinear circuits for accurate HF Bode & harmonics
    const double sr = has_nl ? (base_sr * 2.0) : base_sr;

    CircuitSolver solver;
    std::string err;
    if (!solver.build(netlist, sr, err)) {
        res.error = err;
        return res;
    }
    for (std::size_t i = 0; i < std::min(pot_positions.size(), solver.potentiometer_count()); ++i) {
        solver.set_pot_position(i, static_cast<double>(pot_positions[i]));
    }
    solver.set_battery_voltage(battery_volts, sag_ohms);

    // Settle resting DC offset on output for the active battery voltage
    double dc_out = 0.0;
    const int dc_settle_n = static_cast<int>(std::clamp(sr * 0.015, 256.0, 2048.0));
    for (int i = 0; i < dc_settle_n; ++i) {
        dc_out = solver.process_sample(0.0);
    }

    // 1. Bode Plot: 36 log-spaced frequencies from 20 Hz to 18 kHz using small-signal excitation (0.04 Vpk)
    // Always uses an exact integer number of cycles per frequency so low-end (20-60 Hz) DFT has zero leakage.
    constexpr int kBodePoints = 36;
    constexpr double kFMin = 20.0;
    constexpr double kFMax = 18000.0;
    constexpr double kSmallAmp = 0.04;
    res.bode.reserve(kBodePoints);

    for (int bi = 0; bi < kBodePoints; ++bi) {
        if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) {
            res.error = "Cancelled";
            return res;
        }
        const double t = static_cast<double>(bi) / static_cast<double>(kBodePoints - 1);
        const double freq = kFMin * std::pow(kFMax / kFMin, t);

        const int settle_cycles = (freq < 60.0) ? 1 : 2;
        const int meas_cycles = (freq < 50.0) ? 1 : ((freq < 160.0) ? 2 : ((freq < 600.0) ? 4 : 8));
        const int exact_cycle_samples = std::max(4, static_cast<int>(std::llround(sr / freq)));
        // Use the quantized coherent frequency matching exact_cycle_samples so DFT bins are exact
        const double coherent_freq = sr / static_cast<double>(exact_cycle_samples);
        const double omega = 2.0 * kPi * coherent_freq / sr;

        const int settle_samples = exact_cycle_samples * settle_cycles;
        const int meas_samples = exact_cycle_samples * meas_cycles;

        for (int i = 0; i < settle_samples; ++i) {
            (void)solver.process_sample(kSmallAmp * std::sin(omega * static_cast<double>(i)));
        }

        double re = 0.0;
        double im = 0.0;
        for (int i = 0; i < meas_samples; ++i) {
            const double ph = omega * static_cast<double>(settle_samples + i);
            const double y = solver.process_sample(kSmallAmp * std::sin(ph)) - dc_out;
            re += y * std::sin(ph);
            im += y * std::cos(ph);
        }
        const double scale = 2.0 / static_cast<double>(meas_samples);
        re *= scale;
        im *= scale;
        const double mag = std::sqrt(re * re + im * im) / kSmallAmp;
        const double mag_db = 20.0 * std::log10(std::max(1.0e-5, mag));
        const double phase_deg = std::atan2(im, re) * (180.0 / kPi);

        res.bode.push_back(BodePoint{
            .freq_hz = static_cast<float>(coherent_freq),
            .mag_db = static_cast<float>(std::clamp(mag_db, -60.0, 60.0)),
            .phase_deg = static_cast<float>(phase_deg),
        });
    }

    if (cancel_flag && cancel_flag->load(std::memory_order_acquire)) {
        res.error = "Cancelled";
        return res;
    }

    // 2. Transfer Curve (V_in -> V_out) using a smooth 120 Hz sine sweep over [-1.0V, +1.0V]
    solver.reset_state();
    solver.set_battery_voltage(battery_volts, sag_ohms);
    for (int i = 0; i < 128; ++i) dc_out = solver.process_sample(0.0);
    constexpr int kTransferPoints = 65;
    res.transfer.resize(kTransferPoints);
    const int sweep_len = static_cast<int>(sr / 120.0);
    // Warmup 1 cycle
    for (int i = 0; i < sweep_len; ++i) {
        const double vin = std::sin(2.0 * kPi * static_cast<double>(i) / static_cast<double>(sweep_len));
        (void)solver.process_sample(vin);
    }
    // Capture rising half-cycle (-1.0V -> +1.0V)
    std::vector<double> half_in;
    std::vector<double> half_out;
    half_in.reserve(static_cast<std::size_t>(sweep_len));
    half_out.reserve(static_cast<std::size_t>(sweep_len));
    for (int i = 0; i < sweep_len; ++i) {
        const double ph = -0.5 * kPi + 2.0 * kPi * static_cast<double>(i) / static_cast<double>(sweep_len);
        const double vin = std::sin(ph);
        const double vout = solver.process_sample(vin) - dc_out;
        if (i <= sweep_len / 2) {
            half_in.push_back(vin);
            half_out.push_back(vout);
        }
    }
    for (int k = 0; k < kTransferPoints; ++k) {
        const std::size_t idx = std::min<std::size_t>(
            half_in.size() - 1,
            static_cast<std::size_t>(std::llround(
                static_cast<double>(k) * static_cast<double>(half_in.size() - 1) /
                static_cast<double>(kTransferPoints - 1))));
        res.transfer[static_cast<std::size_t>(k)] = TransferPoint{
            .v_in = static_cast<float>(half_in[idx]),
            .v_out = static_cast<float>(half_out[idx]),
        };
    }

    // 3. Harmonic Spectrum (H1..H5, THD%, Even/Odd ratio) at 1 kHz, 0.35 Vpk
    solver.reset_state();
    solver.set_battery_voltage(battery_volts, sag_ohms);
    constexpr double kHarmFreq = 1000.0;
    constexpr double kHarmAmp = 0.35;
    const int harm_n = std::max(512, static_cast<int>(std::llround(sr / kHarmFreq)) * 16);
    const double harm_w = 2.0 * kPi * kHarmFreq / sr;
    for (int i = 0; i < harm_n / 4; ++i) {
        (void)solver.process_sample(kHarmAmp * std::sin(harm_w * static_cast<double>(i)));
    }
    std::array<double, 5> re_h{};
    std::array<double, 5> im_h{};
    for (int i = 0; i < harm_n; ++i) {
        const double ph = harm_w * static_cast<double>(i);
        const double y = solver.process_sample(kHarmAmp * std::sin(ph)) - dc_out;
        for (int h = 1; h <= 5; ++h) {
            re_h[static_cast<std::size_t>(h - 1)] += y * std::sin(ph * static_cast<double>(h));
            im_h[static_cast<std::size_t>(h - 1)] += y * std::cos(ph * static_cast<double>(h));
        }
    }
    std::array<double, 5> mag_h{};
    for (int h = 0; h < 5; ++h) {
        const double s = 2.0 / static_cast<double>(harm_n);
        mag_h[static_cast<std::size_t>(h)] =
            std::sqrt(re_h[static_cast<std::size_t>(h)] * re_h[static_cast<std::size_t>(h)] +
                      im_h[static_cast<std::size_t>(h)] * im_h[static_cast<std::size_t>(h)]) * s;
    }
    const double h1 = std::max(1.0e-6, mag_h[0]);
    res.harmonics_db[0] = static_cast<float>(20.0 * std::log10(h1));
    double harm_sq_sum = 0.0;
    for (int h = 1; h < 5; ++h) {
        const double ratio = mag_h[static_cast<std::size_t>(h)] / h1;
        res.harmonics_db[static_cast<std::size_t>(h)] =
            static_cast<float>(std::clamp(20.0 * std::log10(std::max(1.0e-5, ratio)), -100.0, 20.0));
        harm_sq_sum += ratio * ratio;
    }
    res.thd_percent = static_cast<float>(std::sqrt(harm_sq_sum) * 100.0);
    const double even_e = mag_h[1] + mag_h[3]; // H2 + H4
    const double odd_e = mag_h[2] + mag_h[4];  // H3 + H5
    res.even_odd_ratio = static_cast<float>(even_e / std::max(1.0e-6, odd_e));

    res.valid = true;
    return res;
}

} // namespace tonegrid::dsp::spice
