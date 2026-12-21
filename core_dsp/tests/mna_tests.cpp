#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/dsp/spice/circuit_solver.hpp"
#include "tonegrid/dsp/spice/mna_solver.hpp"
#include "tonegrid/dsp/spice/netlist.hpp"

namespace {

bool approx_eq(double a, double b, double abs_tol = 1.0e-7) {
    return std::fabs(a - b) <= abs_tol;
}

} // namespace

int main() {
    using namespace tonegrid::dsp::spice;

    // 1. Roadmap acceptance test: 1 V into equal-resistor voltage divider -> 0.5 V
    {
        const char* divider_json = R"({
            "format_version": 1,
            "name": "Equal Voltage Divider",
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": { "a": "in", "b": "out" } },
                { "id": "R2", "type": "R", "value": "10k", "pins": { "a": "out", "b": "0" } }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        if (!parse_netlist_json(divider_json, net, err)) {
            std::cerr << "FAIL: Parse equal divider: " << err << "\n";
            return 1;
        }

        LinearMnaSolver solver;
        if (!solver.build(net, err)) {
            std::cerr << "FAIL: Build equal divider: " << err << "\n";
            return 1;
        }

        const double v_out_1v = solver.solve_output(1.0);
        if (!approx_eq(v_out_1v, 0.5, 1.0e-8)) {
            std::cerr << "FAIL: 1V equal divider expected 0.5V, got " << v_out_1v << "\n";
            return 1;
        }
        if (!approx_eq(solver.node_voltage(net.input_node), 1.0, 1.0e-8) ||
            !approx_eq(solver.node_voltage(kGroundNodeId), 0.0, 1.0e-12)) {
            std::cerr << "FAIL: Input or ground node voltage mismatch\n";
            return 1;
        }

        // Current supplied by 1V source into 20k total load = 50 uA (MNA branch sign: -50 uA)
        if (!approx_eq(std::fabs(solver.input_source_current()), 5.0e-5, 1.0e-9)) {
            std::cerr << "FAIL: Expected |I_in|=50uA, got " << solver.input_source_current() << "\n";
            return 1;
        }

        // Linearity check for negative and zero inputs
        if (!approx_eq(solver.solve_output(-1.0), -0.5, 1.0e-8) ||
            !approx_eq(solver.solve_output(0.0), 0.0, 1.0e-12)) {
            std::cerr << "FAIL: Divider linearity check failed\n";
            return 1;
        }
    }

    // 2. Asymmetric divider: R1 = 10k, R2 = 30k, Vin = 2.0 V -> Vout = 1.5 V
    {
        const char* asym_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "out"] },
                { "id": "R2", "type": "R", "value": "30k", "pins": ["out", "0"] }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        LinearMnaSolver solver;
        if (!parse_netlist_json(asym_json, net, err) || !solver.build(net, err)) {
            std::cerr << "FAIL: Asymmetric divider build: " << err << "\n";
            return 1;
        }
        const double v_out = solver.solve_output(2.0);
        if (!approx_eq(v_out, 1.5, 1.0e-7)) {
            std::cerr << "FAIL: Asymmetric divider expected 1.5V, got " << v_out << "\n";
            return 1;
        }
    }

    // 3. Two-stage resistive ladder (all 10k): V_mid = 0.4 * Vin, V_out = 0.2 * Vin
    {
        const char* ladder_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "mid"] },
                { "id": "R2", "type": "R", "value": "10k", "pins": ["mid", "0"] },
                { "id": "R3", "type": "R", "value": "10k", "pins": ["mid", "out"] },
                { "id": "R4", "type": "R", "value": "10k", "pins": ["out", "0"] }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        LinearMnaSolver solver;
        if (!parse_netlist_json(ladder_json, net, err) || !solver.build(net, err)) {
            std::cerr << "FAIL: Ladder build: " << err << "\n";
            return 1;
        }
        const double v_out = solver.solve_output(5.0);
        const auto mid_node = net.find_node("mid");
        if (!mid_node || !approx_eq(solver.node_voltage(*mid_node), 2.0, 1.0e-7) ||
            !approx_eq(v_out, 1.0, 1.0e-7)) {
            std::cerr << "FAIL: Ladder expected V_mid=2.0V, V_out=1.0V; got " << v_out << "\n";
            return 1;
        }
    }

    // 4. Wheatstone bridge (unbalanced bridge with cross resistor)
    {
        // R1=10k (in-a), R2=10k (a-0), R3=10k (in-b), R4=30k (b-0), R5=10k (a-b)
        // Analytical solution for Vin = 10 V:
        //   At node a: (Va - 10)/10 + Va/10 + (Va - Vb)/10 = 0 => 3*Va - Vb = 10
        //   At node b: (Vb - 10)/10 + Vb/30 + (Vb - Va)/10 = 0 => -3*Va + 7*Vb = 30
        //   Sum: 6*Vb = 40 => Vb = 20/3 V, Va = (10 + 20/3)/3 = 50/9 V
        const char* bridge_json = R"({
            "input_node": "in",
            "output_node": "b",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "a"] },
                { "id": "R2", "type": "R", "value": "10k", "pins": ["a", "0"] },
                { "id": "R3", "type": "R", "value": "10k", "pins": ["in", "b"] },
                { "id": "R4", "type": "R", "value": "30k", "pins": ["b", "0"] },
                { "id": "R5", "type": "R", "value": "10k", "pins": ["a", "b"] }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        LinearMnaSolver solver;
        if (!parse_netlist_json(bridge_json, net, err) || !solver.build(net, err)) {
            std::cerr << "FAIL: Wheatstone bridge build: " << err << "\n";
            return 1;
        }
        const double vb = solver.solve_output(10.0);
        const double va = solver.node_voltage(*net.find_node("a"));
        if (!approx_eq(va, 50.0 / 9.0, 1.0e-6) || !approx_eq(vb, 20.0 / 3.0, 1.0e-6)) {
            std::cerr << "FAIL: Bridge expected Va=" << (50.0 / 9.0) << ", Vb=" << (20.0 / 3.0)
                      << "; got Va=" << va << ", Vb=" << vb << "\n";
            return 1;
        }
    }

    // 5. Linear Potentiometer divider + live set_pot_position updates
    {
        const char* pot_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                {
                    "id": "VR1",
                    "type": "Pot",
                    "label": "Volume",
                    "value": "100k",
                    "taper": "linear",
                    "position": 0.5,
                    "pins": { "cw": "in", "wiper": "out", "ccw": "0" }
                }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        LinearMnaSolver solver;
        if (!parse_netlist_json(pot_json, net, err) || !solver.build(net, err)) {
            std::cerr << "FAIL: Pot divider build: " << err << "\n";
            return 1;
        }

        const double positions[] = {0.0, 0.25, 0.5, 0.75, 1.0};
        for (double pos : positions) {
            if (!solver.set_pot_position(0, pos)) {
                std::cerr << "FAIL: set_pot_position failed at " << pos << "\n";
                return 1;
            }
            const double v_out = solver.solve_output(1.0);
            if (!approx_eq(v_out, pos, 1.0e-5)) {
                std::cerr << "FAIL: Pot at " << pos << " expected " << pos << "V, got " << v_out << "\n";
                return 1;
            }
        }
    }

    // 6. Rejects unsupported reactive components cleanly in linear DC solver
    {
        const char* rc_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "out"] },
                { "id": "C1", "type": "C", "value": "47n", "pins": ["out", "0"] }
            ]
        })";
        CircuitNetlist net;
        std::string err;
        LinearMnaSolver solver;
        if (!parse_netlist_json(rc_json, net, err)) {
            std::cerr << "FAIL: Parse RC netlist: " << err << "\n";
            return 1;
        }
        if (solver.build(net, err) || err.empty()) {
            std::cerr << "FAIL: LinearMnaSolver should reject Capacitor until Step 3.3\n";
            return 1;
        }
    }

    // 7. Step 3.3: Trapezoidal RC Low-Pass step response & AC Bode response at 48 kHz and 44.1 kHz
    {
        const char* rc_lpf_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "out"] },
                { "id": "C1", "type": "C", "value": "10nF", "pins": ["out", "0"] }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        if (!parse_netlist_json(rc_lpf_json, net, err)) {
            std::cerr << "FAIL: Parse RC LPF: " << err << "\n";
            return 1;
        }

        // tau = R * C = 10k * 10nF = 100 us; fc = 1 / (2*pi*tau) = 1591.549 Hz
        for (double fs : {48000.0, 44100.0}) {
            CircuitSolver solver;
            if (!solver.build(net, fs, err)) {
                std::cerr << "FAIL: Build RC LPF at " << fs << " Hz: " << err << "\n";
                return 1;
            }

            // 7a. Unit step response: trapezoidal rule has exact half-sample step center (n - 0.5)*dt
            const int samples_at_tau = static_cast<int>(std::llround(fs * 1.0e-4));
            double v_at_tau = 0.0;
            for (int n = 1; n <= samples_at_tau; ++n) {
                v_at_tau = solver.process_sample(1.0);
            }
            const double t_eff = (static_cast<double>(samples_at_tau) - 0.5) / fs;
            const double expected_step = 1.0 - std::exp(-t_eff / 1.0e-4);
            if (!approx_eq(v_at_tau, expected_step, 0.005)) {
                std::cerr << "FAIL: RC step response at fs=" << fs << ": got " << v_at_tau
                          << ", expected ~" << expected_step << "\n";
                return 1;
            }

            // 7b. AC steady-state gain check: low freq (~1.0), cutoff (~0.707), high freq (<0.2)
            auto measure_gain = [&](double freq_hz) {
                solver.reset_state();
                constexpr double kTwoPi = 6.28318530717958647692;
                const int warmup = static_cast<int>(fs * 0.05);
                const int measure = static_cast<int>(fs * 0.05);
                double peak = 0.0;
                for (int i = 0; i < warmup + measure; ++i) {
                    const double vin = std::sin(kTwoPi * freq_hz * static_cast<double>(i) / fs);
                    const double vout = solver.process_sample(vin);
                    if (i >= warmup) {
                        peak = std::max(peak, std::fabs(vout));
                    }
                }
                return peak;
            };

            const double g_low = measure_gain(100.0);
            const double g_fc = measure_gain(1591.5494);
            const double g_high = measure_gain(10000.0);
            if (g_low < 0.99 || g_low > 1.01 ||
                std::fabs(g_fc - 0.7071) > 0.03 ||
                g_high > 0.20) {
                std::cerr << "FAIL: RC LPF Bode check at fs=" << fs
                          << " (g_low=" << g_low << ", g_fc=" << g_fc << ", g_high=" << g_high << ")\n";
                return 1;
            }
        }
    }

    // 8. Step 3.3: RC High-Pass DC blocking test
    {
        const char* rc_hpf_json = R"({
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "C1", "type": "C", "value": "100nF", "pins": ["in", "out"] },
                { "id": "R1", "type": "R", "value": "10k", "pins": ["out", "0"] }
            ]
        })";
        CircuitNetlist net;
        std::string err;
        CircuitSolver solver;
        if (!parse_netlist_json(rc_hpf_json, net, err) || !solver.build(net, 48000.0, err)) {
            std::cerr << "FAIL: Build RC HPF: " << err << "\n";
            return 1;
        }
        double v_dc = 0.0;
        for (int i = 0; i < 4800; ++i) { // 100 ms >> tau = 1 ms
            v_dc = solver.process_sample(1.0);
        }
        if (std::fabs(v_dc) > 1.0e-5) {
            std::cerr << "FAIL: RC HPF did not block DC (got " << v_dc << ")\n";
            return 1;
        }
    }

    // 9. Step 3.3: Engine pre-NAM SPICE integration with rc_tone_filter.json & rc_tone_stack.json
    {
        using tonegrid::dsp::Engine;
        using tonegrid::dsp::EngineConfig;
        using tonegrid::dsp::SignalSource;

        auto measure_engine_rms = [](Engine& eng, double freq_hz) {
            constexpr double kFs = 48000.0;
            constexpr double kTwoPi = 6.28318530717958647692;
            constexpr std::uint32_t kBlock = 256;
            std::vector<float> in_buf(kBlock);
            std::vector<float> out_buf(kBlock);
            double sum_sq = 0.0;
            std::size_t counted = 0;
            for (int b = 0; b < 32; ++b) {
                for (std::uint32_t i = 0; i < kBlock; ++i) {
                    const double n = static_cast<double>(b * kBlock + i);
                    in_buf[i] = static_cast<float>(0.5 * std::sin(kTwoPi * freq_hz * n / kFs));
                }
                eng.process_duplex(in_buf.data(), 1, out_buf.data(), 1, kBlock);
                if (b >= 16) {
                    for (float s : out_buf) {
                        sum_sq += static_cast<double>(s) * static_cast<double>(s);
                        ++counted;
                    }
                }
            }
            return std::sqrt(sum_sq / static_cast<double>(counted));
        };

        Engine eng;
        eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        eng.set_signal_source(SignalSource::LiveGuitar);
        eng.set_bypass_monitoring(true);

        std::string err;
        const std::filesystem::path lpf_path(TONEGRID_CIRCUITS_DIR "/rc_tone_filter.json");
        if (!eng.spice_processor().load_from_file(lpf_path, err)) {
            std::cerr << "FAIL: Load rc_tone_filter.json: " << err << "\n";
            return 1;
        }

        eng.spice_processor().set_pot_position(0, 1.0f); // Bright (CW)
        const double rms_bright = measure_engine_rms(eng, 3000.0);
        eng.spice_processor().set_pot_position(0, 0.0f); // Dark (CCW)
        const double rms_dark = measure_engine_rms(eng, 3000.0);

        if (!(rms_bright > rms_dark * 4.0)) {
            std::cerr << "FAIL: RC Tone pot did not roll off 3 kHz highs (bright="
                      << rms_bright << ", dark=" << rms_dark << ")\n";
            return 1;
        }

        // Passive bass/treble tilt tone stack: Tone=0 boosts bass vs treble, Tone=1 boosts treble vs bass
        const std::filesystem::path stack_path(TONEGRID_CIRCUITS_DIR "/rc_tone_stack.json");
        if (!eng.spice_processor().load_from_file(stack_path, err)) {
            std::cerr << "FAIL: Load rc_tone_stack.json: " << err << "\n";
            return 1;
        }

        eng.spice_processor().set_pot_position(0, 0.0f); // Bass side
        const double stack_bass_at_0 = measure_engine_rms(eng, 120.0);
        const double stack_treble_at_0 = measure_engine_rms(eng, 4000.0);

        eng.spice_processor().set_pot_position(0, 1.0f); // Treble side
        const double stack_bass_at_1 = measure_engine_rms(eng, 120.0);
        const double stack_treble_at_1 = measure_engine_rms(eng, 4000.0);

        if (!(stack_bass_at_0 > stack_treble_at_0 * 3.0 &&
              stack_treble_at_1 > stack_bass_at_1 * 3.0)) {
            std::cerr << "FAIL: Tone stack tilt check failed (at 0: bass=" << stack_bass_at_0
                      << " treble=" << stack_treble_at_0 << "; at 1: bass=" << stack_bass_at_1
                      << " treble=" << stack_treble_at_1 << ")\n";
            return 1;
        }
    }

    // 10. Step 3.4: Shockley diode clipping (Germanium < Silicon < LED), asymmetry, and zero-NaN stress
    {
        auto measure_clip_peaks = [](const std::filesystem::path& path, double amp_v, double& out_pos, double& out_neg) -> bool {
            CircuitNetlist net;
            std::string err;
            CircuitSolver solver;
            if (!parse_netlist_file(path, net, err) || !solver.build(net, 48000.0, err)) {
                std::cerr << "FAIL: Build diode clipper " << path.string() << ": " << err << "\n";
                return false;
            }
            solver.set_pot_position(0, 1.0); // Full output level
            out_pos = 0.0;
            out_neg = 0.0;
            constexpr double kTwoPi = 6.28318530717958647692;
            for (int i = 0; i < 4800; ++i) {
                const double vin = amp_v * std::sin(kTwoPi * 220.0 * static_cast<double>(i) / 48000.0);
                const double vout = solver.process_sample(vin);
                if (!std::isfinite(vout)) {
                    std::cerr << "FAIL: Diode clipper produced NaN/Inf at sample " << i << "\n";
                    return false;
                }
                if (i >= 2400) {
                    out_pos = std::max(out_pos, vout);
                    out_neg = std::min(out_neg, vout);
                }
            }
            return true;
        };

        double ge_pos = 0.0, ge_neg = 0.0;
        double si_pos = 0.0, si_neg = 0.0;
        double led_pos = 0.0, led_neg = 0.0;
        if (!measure_clip_peaks(TONEGRID_CIRCUITS_DIR "/clipper_germanium_1n34a.json", 3.0, ge_pos, ge_neg) ||
            !measure_clip_peaks(TONEGRID_CIRCUITS_DIR "/clipper_silicon_1n4148.json", 3.0, si_pos, si_neg) ||
            !measure_clip_peaks(TONEGRID_CIRCUITS_DIR "/clipper_led.json", 3.0, led_pos, led_neg)) {
            return 1;
        }

        // Physical ordering: Ge (~0.25-0.38V) < Si 1N4148 (~0.55-0.75V) < LED (~1.4-2.1V) < input (3.0V)
        if (!(ge_pos > 0.15 && ge_pos < si_pos && si_pos < led_pos && led_pos < 2.5)) {
            std::cerr << "FAIL: Diode clipping threshold ordering failed (Ge=" << ge_pos
                      << ", Si=" << si_pos << ", LED=" << led_pos << ")\n";
            return 1;
        }
        // Symmetric antiparallel pairs should clip symmetrically
        if (!approx_eq(si_pos, -si_neg, 0.02)) {
            std::cerr << "FAIL: Symmetric Si clipper asymmetry: +" << si_pos << " / " << si_neg << "\n";
            return 1;
        }

        // Extreme transient stress test (+/- 50 V square wave): must NEVER produce NaN/Inf
        CircuitNetlist si_net;
        std::string err;
        CircuitSolver stress_solver;
        if (!parse_netlist_file(TONEGRID_CIRCUITS_DIR "/clipper_silicon_1n4148.json", si_net, err) ||
            !stress_solver.build(si_net, 48000.0, err)) {
            std::cerr << "FAIL: Stress solver build: " << err << "\n";
            return 1;
        }
        for (int i = 0; i < 1000; ++i) {
            const double vin = ((i / 10) % 2 == 0) ? 50.0 : -50.0;
            const double vout = stress_solver.process_sample(vin);
            if (!std::isfinite(vout) || std::fabs(vout) > 20.0) {
                std::cerr << "FAIL: Diode stress test diverged at sample " << i << ": " << vout << "\n";
                return 1;
            }
        }
    }

    // 11. Step 3.5: OpAmp non-inverting gain, Tube Screamer pushing NAM, BJT LPB-1 & JFET Booster
    {
        // 11a. OpAmp non-inverting gain = 1 + Rf/Rg = 1 + 90k/10k = 10.0x, rail clip at +/-3.5V
        const char* opamp_json = R"({
            "input_node": "in",
            "output_node": "out",
            "supply_voltage": 9.0,
            "components": [
                { "id": "U1", "type": "OpAmp", "gain": 100000, "rail_voltage": 3.5,
                  "pins": { "in_pos": "in", "in_neg": "fb", "out": "out" } },
                { "id": "Rf", "type": "R", "value": "90k", "pins": ["out", "fb"] },
                { "id": "Rg", "type": "R", "value": "10k", "pins": ["fb", "0"] }
            ]
        })";
        CircuitNetlist oa_net;
        std::string err;
        CircuitSolver oa_solver;
        if (!parse_netlist_json(opamp_json, oa_net, err) || !oa_solver.build(oa_net, 48000.0, err)) {
            std::cerr << "FAIL: OpAmp build: " << err << "\n";
            return 1;
        }
        const double v_lin = oa_solver.process_sample(0.1);
        if (!approx_eq(v_lin, 1.0, 0.01)) {
            std::cerr << "FAIL: OpAmp 10x gain expected 1.0V, got " << v_lin << "\n";
            return 1;
        }
        const double v_sat = oa_solver.process_sample(2.0);
        if (!(v_sat > 3.0 && v_sat <= 3.6)) {
            std::cerr << "FAIL: OpAmp rail saturation expected ~3.5V, got " << v_sat << "\n";
            return 1;
        }

        // 11b. Tube Screamer (tube_screamer.json): 720 Hz mid-hump + pushing NAM amp
        CircuitNetlist ts_net;
        CircuitSolver ts_solver;
        if (!parse_netlist_file(TONEGRID_CIRCUITS_DIR "/tube_screamer.json", ts_net, err) ||
            !ts_solver.build(ts_net, 48000.0, err)) {
            std::cerr << "FAIL: Tube Screamer build: " << err << "\n";
            return 1;
        }
        ts_solver.set_pot_position(0, 0.8); // Drive
        ts_solver.set_pot_position(1, 0.7); // Tone
        ts_solver.set_pot_position(2, 1.0); // Level

        auto measure_ts_rms = [&](double freq_hz, double amp) {
            ts_solver.reset_state();
            constexpr double kTwoPi = 6.28318530717958647692;
            double sum_sq = 0.0;
            int count = 0;
            for (int i = 0; i < 4800; ++i) {
                const double vin = amp * std::sin(kTwoPi * freq_hz * static_cast<double>(i) / 48000.0);
                const double vout = ts_solver.process_sample(vin);
                if (!std::isfinite(vout)) return -1.0;
                if (i >= 2400) {
                    sum_sq += vout * vout;
                    ++count;
                }
            }
            return std::sqrt(sum_sq / static_cast<double>(count));
        };
        const double ts_bass_rms = measure_ts_rms(80.0, 0.005);
        const double ts_mid_rms = measure_ts_rms(1000.0, 0.005);
        if (!(ts_mid_rms > ts_bass_rms * 2.5)) {
            std::cerr << "FAIL: Tube Screamer mid-hump expected 1kHz >> 80Hz (80Hz="
                      << ts_bass_rms << ", 1kHz=" << ts_mid_rms << ")\n";
            return 1;
        }

        // 11c. BJT LPB-1 Booster & JFET Booster: valid DC bias, zero DC offset at output, AC gain > 2x
        for (const char* booster_file : {
                 TONEGRID_CIRCUITS_DIR "/lpb1_bjt_booster.json",
                 TONEGRID_CIRCUITS_DIR "/jfet_booster.json",
             }) {
            CircuitNetlist b_net;
            CircuitSolver b_solver;
            if (!parse_netlist_file(booster_file, b_net, err) ||
                !b_solver.build(b_net, 48000.0, err)) {
                std::cerr << "FAIL: Build booster " << booster_file << ": " << err << "\n";
                return 1;
            }
            b_solver.set_pot_position(0, 1.0); // Full Boost

            // Check DC operating point produces zero output offset
            const double dc_out = b_solver.process_sample(0.0);
            if (std::fabs(dc_out) > 1.0e-3) {
                std::cerr << "FAIL: Booster " << booster_file << " DC offset=" << dc_out << "\n";
                return 1;
            }

            // Check small-signal AC gain at 1 kHz (20 mV peak input)
            constexpr double kTwoPi = 6.28318530717958647692;
            double out_peak = 0.0;
            for (int i = 0; i < 4800; ++i) {
                const double vin = 0.02 * std::sin(kTwoPi * 1000.0 * static_cast<double>(i) / 48000.0);
                const double vout = b_solver.process_sample(vin);
                if (!std::isfinite(vout)) {
                    std::cerr << "FAIL: Booster " << booster_file << " produced NaN/Inf\n";
                    return 1;
                }
                if (i >= 2400) {
                    out_peak = std::max(out_peak, std::fabs(vout));
                }
            }
            const double ac_gain = out_peak / 0.02;
            if (ac_gain < 2.0) {
                std::cerr << "FAIL: Booster " << booster_file << " AC gain too low: " << ac_gain << "x\n";
                return 1;
            }
        }

#ifdef TONEGRID_NAM_EXAMPLE_MODELS_DIR
        // 11d. Roadmap acceptance check: Tube Screamer genuinely boosts/pushes loaded NAM amp
        using tonegrid::dsp::Engine;
        using tonegrid::dsp::EngineConfig;
        using tonegrid::dsp::SignalSource;

        Engine stack_eng;
        stack_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        stack_eng.set_signal_source(SignalSource::LiveGuitar);
        stack_eng.set_bypass_monitoring(true);

        const std::filesystem::path wavenet_path =
            std::filesystem::path(TONEGRID_NAM_EXAMPLE_MODELS_DIR) / "wavenet.nam";
        if (!stack_eng.nam_processor().load_from_file(wavenet_path, err) ||
            !stack_eng.spice_processor().load_from_file(TONEGRID_CIRCUITS_DIR "/tube_screamer.json", err)) {
            std::cerr << "FAIL: Load TS + NAM stack: " << err << "\n";
            return 1;
        }
        stack_eng.spice_processor().set_pot_position(0, 0.8f); // Drive
        stack_eng.spice_processor().set_pot_position(1, 0.7f); // Tone
        stack_eng.spice_processor().set_pot_position(2, 1.0f); // Level

        auto run_guitar_riff_rms = [&](bool ts_bypassed) {
            stack_eng.set_spice_bypass(ts_bypassed);
            stack_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
            std::vector<float> in_blk(256);
            std::vector<float> out_blk(256);
            double sum_sq = 0.0;
            std::size_t n_cnt = 0;
            constexpr double kTwoPi = 6.28318530717958647692;
            for (int b = 0; b < 24; ++b) {
                for (int i = 0; i < 256; ++i) {
                    const double t = static_cast<double>(b * 256 + i) / 48000.0;
                    // Realistic dry guitar pickup chord (0.08 V peak)
                    in_blk[static_cast<std::size_t>(i)] = static_cast<float>(
                        0.05 * std::sin(kTwoPi * 330.0 * t) +
                        0.03 * std::sin(kTwoPi * 660.0 * t));
                }
                stack_eng.process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
                if (b >= 12) {
                    for (float s : out_blk) {
                        if (!std::isfinite(s)) return -1.0;
                        sum_sq += static_cast<double>(s) * static_cast<double>(s);
                        ++n_cnt;
                    }
                }
            }
            return std::sqrt(sum_sq / static_cast<double>(n_cnt));
        };

        const double nam_dry_rms = run_guitar_riff_rms(/*ts_bypassed=*/true);
        const double nam_ts_rms = run_guitar_riff_rms(/*ts_bypassed=*/false);
        if (!(nam_dry_rms > 0.0 && nam_ts_rms > nam_dry_rms * 1.15)) {
            std::cerr << "FAIL: Tube Screamer did not push NAM amp (dry="
                      << nam_dry_rms << ", with TS=" << nam_ts_rms << ")\n";
            return 1;
        }
#endif
    }

    // 12. Step 4.4: DIP-8 IC Macromodels (LM386 20x/200x, Dual TL072 DIP-8, ProCo Rat LM308, Ruby LM386)
    {
        std::string err;

        // 12a. LM386 DIP-8 with open pins 1 & 8 -> gain ~20x small signal, rail-clipped at large signal
        const char* kLm386Dip8 = R"({
            "format_version": 1,
            "name": "LM386 DIP-8 Test",
            "supply_voltage": 9.0,
            "input_node": "in",
            "output_node": "out",
            "components": [
                {"id": "U1", "type": "IC", "model": "LM386",
                 "pins": {"1": "n_g1", "2": "0", "3": "in", "4": "0", "5": "out", "6": "vcc", "7": "n_byp", "8": "n_g8"}},
                {"id": "Rload", "type": "R", "value": "1k", "pins": {"a": "out", "b": "0"}}
            ]
        })";
        CircuitNetlist net;
        CircuitSolver solver;
        if (!parse_netlist_json(kLm386Dip8, net, err) || !solver.build(net, 48000.0, err)) {
            std::cerr << "FAIL: Build LM386 DIP-8: " << err << "\n";
            return 1;
        }
        const double small_out = solver.process_sample(0.01); // 10 mV -> ~200 mV
        const double large_out = solver.process_sample(1.0);  // 1 V -> rail-clamped near ~3.7 V
        if (!(std::fabs(small_out - 0.198) < 0.03 && large_out > 2.8 && large_out < 4.0)) {
            std::cerr << "FAIL: LM386 gain/rail check failed (small=" << small_out << ", large=" << large_out << ")\n";
            return 1;
        }

        // 12b. Dual TL072 DIP-8 cascaded (Stage A 2x -> Stage B 3x = 6x total)
        const char* kDualTl072 = R"({
            "format_version": 1,
            "name": "TL072 Dual DIP-8 Cascade",
            "supply_voltage": 9.0,
            "input_node": "in",
            "output_node": "out",
            "components": [
                {"id": "U1", "type": "OpAmp", "model": "TL072",
                 "pins": {"1": "n_mid", "2": "n_fba", "3": "in", "4": "0", "5": "n_mid", "6": "n_fbb", "7": "out", "8": "vcc"}},
                {"id": "R1", "type": "R", "value": "10k", "pins": {"a": "n_mid", "b": "n_fba"}},
                {"id": "R2", "type": "R", "value": "10k", "pins": {"a": "n_fba", "b": "0"}},
                {"id": "R3", "type": "R", "value": "20k", "pins": {"a": "out", "b": "n_fbb"}},
                {"id": "R4", "type": "R", "value": "10k", "pins": {"a": "n_fbb", "b": "0"}}
            ]
        })";
        if (!parse_netlist_json(kDualTl072, net, err) || !solver.build(net, 48000.0, err)) {
            std::cerr << "FAIL: Build Dual TL072 DIP-8: " << err << "\n";
            return 1;
        }
        const double dual_out = solver.process_sample(0.1); // 0.1V * 2 * 3 = 0.6V
        if (!approx_eq(dual_out, 0.6, 0.02)) {
            std::cerr << "FAIL: Dual TL072 cascade expected ~0.6V, got " << dual_out << "\n";
            return 1;
        }

        // 12c. ProCo Rat (LM308), Ruby Mini Amp (LM386), & Marshall JCM800 (Guv'nor + LM386P) presets
        for (const char* preset : {TONEGRID_CIRCUITS_DIR "/proco_rat_lm308.json",
                                   TONEGRID_CIRCUITS_DIR "/ruby_lm386_amp.json",
                                   TONEGRID_CIRCUITS_DIR "/jcm800_guvnor_lm386.json",
                                   TONEGRID_CIRCUITS_DIR "/jcm800_preamp_only.json"}) {
            CircuitNetlist pnet;
            CircuitSolver psolver;
            if (!parse_netlist_file(preset, pnet, err) || !psolver.build(pnet, 48000.0, err)) {
                std::cerr << "FAIL: Build IC preset " << preset << ": " << err << "\n";
                return 1;
            }
            double peak = 0.0;
            constexpr double kTwoPi = 6.28318530717958647692;
            for (int i = 0; i < 2400; ++i) {
                const double vin = 0.15 * std::sin(kTwoPi * 330.0 * static_cast<double>(i) / 48000.0);
                const double vout = psolver.process_sample(vin);
                if (!std::isfinite(vout)) {
                    std::cerr << "FAIL: NaN/Inf in IC preset " << preset << "\n";
                    return 1;
                }
                if (i >= 1200) peak = std::max(peak, std::fabs(vout));
            }
            if (!(peak > 0.05 && peak < 6.0)) {
                std::cerr << "FAIL: Unexpected output peak in " << preset << ": " << peak << "\n";
                return 1;
            }
        }

        // 12d. Verify JCM800 + LM386P interactive controls (Gain, Bass, Treble, Master)
        {
            CircuitNetlist jnet;
            CircuitSolver jsolver;
            if (!parse_netlist_file(TONEGRID_CIRCUITS_DIR "/jcm800_guvnor_lm386.json", jnet, err) ||
                !jsolver.build(jnet, 48000.0, err)) {
                std::cerr << "FAIL: Build jcm800_guvnor_lm386.json: " << err << "\n";
                return 1;
            }
            auto measure_rms = [&](double freq_hz, double amp_v) {
                jsolver.reset_state();
                double sum_sq = 0.0;
                int cnt = 0;
                constexpr double kTwoPi = 6.28318530717958647692;
                for (int i = 0; i < 4800; ++i) {
                    const double vin = amp_v * std::sin(kTwoPi * freq_hz * static_cast<double>(i) / 48000.0);
                    const double vout = jsolver.process_sample(vin);
                    if (i >= 2400) {
                        sum_sq += vout * vout;
                        ++cnt;
                    }
                }
                return std::sqrt(sum_sq / static_cast<double>(cnt));
            };
            // Gain pot (idx 0): 0.9 > 0.05 on small 10mV signal
            jsolver.set_pot_position(0, 0.05);
            const double g_low = measure_rms(440.0, 0.01);
            jsolver.set_pot_position(0, 0.90);
            const double g_high = measure_rms(440.0, 0.01);
            if (!(g_high > g_low * 2.5)) {
                std::cerr << "FAIL: JCM800 Gain check (low=" << g_low << ", high=" << g_high << ")\n";
                return 1;
            }
            // Treble pot (idx 3): 1.0 > 0.1 at 3 kHz
            jsolver.set_pot_position(0, 0.3);
            jsolver.set_pot_position(3, 0.1);
            const double tr_low = measure_rms(3000.0, 0.01);
            jsolver.set_pot_position(3, 1.0);
            const double tr_high = measure_rms(3000.0, 0.01);
            if (!(tr_high > tr_low * 1.5)) {
                std::cerr << "FAIL: JCM800 Treble check (low=" << tr_low << ", high=" << tr_high << ")\n";
                return 1;
            }
            // Master pot (idx 5): 0.9 > 0.1
            jsolver.set_pot_position(5, 0.1);
            const double m_low = measure_rms(440.0, 0.02);
            jsolver.set_pot_position(5, 0.9);
            const double m_high = measure_rms(440.0, 0.02);
            if (!(m_high > m_low * 3.0)) {
                std::cerr << "FAIL: JCM800 Master check (low=" << m_low << ", high=" << m_high << ")\n";
                return 1;
            }

            // 12e. Anti-squeal / L-stability regression test: drive hard into rail clipping, then silence.
            // Must NOT enter a sustained high-frequency limit cycle (12 kHz / Nyquist trapezoidal ringing).
            jsolver.reset_state();
            jsolver.set_pot_position(0, 0.95); // Max Gain
            jsolver.set_pot_position(4, 0.70); // Level
            jsolver.set_pot_position(5, 0.70); // Master
            double play_peak = 0.0;
            constexpr double kTwoPi = 6.28318530717958647692;
            for (int i = 0; i < 9600; ++i) {
                const double vin = 0.8 * std::sin(kTwoPi * 220.0 * static_cast<double>(i) / 48000.0);
                const double y = jsolver.process_sample(vin);
                if (!std::isfinite(y)) {
                    std::cerr << "FAIL: JCM800 hot drive produced NaN/Inf\n";
                    return 1;
                }
                if (i >= 4800) play_peak = std::max(play_peak, std::fabs(y));
            }
            // 300 ms silence
            double tail_sq = 0.0;
            double tail_nyq_sq = 0.0;
            double prev_y = 0.0;
            int tail_cnt = 0;
            for (int i = 0; i < 14400; ++i) {
                const double y = jsolver.process_sample(0.0);
                const double d = 0.5 * (y - prev_y);
                prev_y = y;
                if (i >= 12000) {
                    tail_sq += y * y;
                    tail_nyq_sq += d * d;
                    ++tail_cnt;
                }
            }
            const double tail_rms = std::sqrt(tail_sq / static_cast<double>(tail_cnt));
            const double tail_nyq = std::sqrt(tail_nyq_sq / static_cast<double>(tail_cnt));
            if (!(play_peak > 0.3 && tail_rms < 1.0e-3 && tail_nyq < 1.0e-5)) {
                std::cerr << "FAIL: JCM800 anti-squeal check failed (play_peak=" << play_peak
                          << ", tail_rms=" << tail_rms << ", tail_nyq=" << tail_nyq << ")\n";
                return 1;
            }
        }

        // 12f. Serial multi-pedal SPICE chain: Slot 0 (Tube Screamer) -> Slot 1 (Marshall JCM800 Preamp)
        {
            tonegrid::dsp::Engine chain_eng;
            chain_eng.prepare(tonegrid::dsp::EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
            chain_eng.set_signal_source(tonegrid::dsp::SignalSource::LiveGuitar);
            chain_eng.set_bypass_monitoring(true);

            if (!chain_eng.spice_slot(0).load_from_file(TONEGRID_CIRCUITS_DIR "/tube_screamer.json", err) ||
                !chain_eng.spice_slot(1).load_from_file(TONEGRID_CIRCUITS_DIR "/jcm800_preamp_only.json", err)) {
                std::cerr << "FAIL: Load 2-pedal chain: " << err << "\n";
                return 1;
            }
            chain_eng.spice_slot(0).set_pot_position(0, 0.8f); // TS Drive
            chain_eng.spice_slot(0).set_pot_position(2, 0.9f); // TS Level
            chain_eng.spice_slot(1).set_pot_position(0, 0.5f); // JCM800 Gain

            auto measure_chain_rms = [&](bool slot0_bypass) {
                chain_eng.set_spice_slot_bypass(0, slot0_bypass);
                chain_eng.prepare(tonegrid::dsp::EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
                std::vector<float> in_blk(256, 0.0f);
                std::vector<float> out_blk(256, 0.0f);
                double sum_sq = 0.0;
                int cnt = 0;
                constexpr double kTwoPi = 6.28318530717958647692;
                for (int b = 0; b < 20; ++b) {
                    for (int i = 0; i < 256; ++i) {
                        in_blk[static_cast<std::size_t>(i)] = static_cast<float>(
                            0.015 * std::sin(kTwoPi * 330.0 * static_cast<double>(b * 256 + i) / 48000.0));
                    }
                    chain_eng.process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
                    if (b >= 10) {
                        for (float s : out_blk) {
                            if (!std::isfinite(s)) return -1.0;
                            sum_sq += static_cast<double>(s) * static_cast<double>(s);
                            ++cnt;
                        }
                    }
                }
                return std::sqrt(sum_sq / static_cast<double>(cnt));
            };

            const double jcm_only = measure_chain_rms(/*slot0_bypass=*/true);
            const double ts_into_jcm = measure_chain_rms(/*slot0_bypass=*/false);
            if (!(jcm_only > 0.0 && ts_into_jcm > jcm_only * 1.25)) {
                std::cerr << "FAIL: TS808 -> JCM800 serial chain boost failed (only="
                          << jcm_only << ", chain=" << ts_into_jcm << ")\n";
                return 1;
            }
        }
    }

    std::cout << "spice_mna_tests PASSED\n";
    return 0;
}
