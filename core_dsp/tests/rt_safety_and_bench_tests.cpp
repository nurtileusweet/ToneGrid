// Strict Release-active EIGEN_RUNTIME_NO_MALLOC enforcement + global operator new trap,
// Windowed-Sinc IR resampler fidelity test, SPICE JSON fuzzer, and 26-preset 48kHz/64f CPU benchmark.
#include "eigen_rt_assert.hpp"
#include <Eigen/Dense>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <new>
#include <random>
#include <string>
#include <vector>

#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/dsp/ir_convolver.hpp"
#include "tonegrid/dsp/spectrum_analyzer.hpp"
#include "tonegrid/dsp/spice/circuit_solver.hpp"
#include "tonegrid/dsp/spice/mna_solver.hpp"
#include "tonegrid/dsp/spice/netlist.hpp"
#include "tonegrid/dsp/spice/spice_processor.hpp"

namespace {

thread_local bool g_trap_cpp_new = false;
thread_local std::size_t g_trapped_new_calls = 0;

struct ScopedRtNoAllocGuard {
    ScopedRtNoAllocGuard() noexcept {
        g_trapped_new_calls = 0;
        g_trap_cpp_new = true;
        Eigen::internal::set_is_malloc_allowed(false);
    }
    ~ScopedRtNoAllocGuard() noexcept {
        Eigen::internal::set_is_malloc_allowed(true);
        g_trap_cpp_new = false;
    }
};

} // namespace

void* operator new(std::size_t sz) {
    if (g_trap_cpp_new) {
        ++g_trapped_new_calls;
    }
    if (sz == 0) {
        sz = 1;
    }
    if (void* p = std::malloc(sz)) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t sz) {
    if (g_trap_cpp_new) {
        ++g_trapped_new_calls;
    }
    if (sz == 0) {
        sz = 1;
    }
    if (void* p = std::malloc(sz)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

void operator delete[](void* p) noexcept {
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

int main() {
    std::set_terminate([]() {
        std::cerr << "TERMINATE: ";
        if (auto ep = std::current_exception()) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& e) {
                std::cerr << "std::exception: " << e.what();
            } catch (...) {
                std::cerr << "unknown exception";
            }
        } else {
            std::cerr << "no active exception";
        }
        std::cerr << std::endl;
        std::_Exit(42);
    });
    std::cerr << std::unitbuf;
    std::cout << std::unitbuf;
    std::cout << "[rt_safety] start\n";
    namespace fs = std::filesystem;
    using namespace tonegrid::dsp;
    using namespace tonegrid::dsp::spice;

    const fs::path circuits_dir(TONEGRID_CIRCUITS_DIR);
    std::vector<fs::path> preset_files;
    for (const auto& entry : fs::directory_iterator(circuits_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            preset_files.push_back(entry.path());
        }
    }
    std::sort(preset_files.begin(), preset_files.end());
    if (preset_files.size() < 26) {
        std::cerr << "FAIL: Expected at least 26 built-in presets, found " << preset_files.size() << "\n";
        return 1;
    }

    // -------------------------------------------------------------------------
    // 1. Strict Zero-Allocation Check on LinearMnaSolver, CircuitSolver, Engine & SpectrumAnalyzer
    // -------------------------------------------------------------------------
    {
        const char* pot_div = R"({
            "input_node": "in", "output_node": "out",
            "components": [
                {"id": "VR1", "type": "Pot", "value": "100k", "pins": {"cw": "in", "wiper": "out", "ccw": "0"}}
            ]
        })";
        CircuitNetlist net;
        std::string err;
        LinearMnaSolver lin_solver;
        if (!parse_netlist_json(pot_div, net, err) || !lin_solver.build(net, err)) {
            std::cerr << "FAIL: LinearMnaSolver build failed: " << err << "\n";
            return 1;
        }
        {
            ScopedRtNoAllocGuard guard;
            if (!lin_solver.set_pot_position(0, 0.35)) {
                std::cerr << "FAIL: LinearMnaSolver::set_pot_position returned false\n";
                return 1;
            }
            const double y = lin_solver.solve_output(1.0);
            if (!std::isfinite(y) || std::fabs(y - 0.35) > 1.0e-4) {
                std::cerr << "FAIL: LinearMnaSolver output mismatch\n";
                return 1;
            }
            if (g_trapped_new_calls != 0) {
                std::cerr << "FAIL: LinearMnaSolver allocated heap memory (" << g_trapped_new_calls << " calls)\n";
                return 1;
            }
        }

        // Test full 4-slot Engine + NoiseGate + IR + SpectrumAnalyzer with zero allocations
        Engine engine;
        engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 64});
        engine.set_signal_source(SignalSource::LiveGuitar);
        engine.set_bypass_monitoring(true);
        engine.noise_gate().set_enabled(true);

        if (!engine.spice_slot(0).load_from_file(circuits_dir / "tube_screamer.json", err) ||
            !engine.spice_slot(1).load_from_file(circuits_dir / "jcm800_preamp_only.json", err) ||
            !engine.spice_slot(2).load_from_file(circuits_dir / "tube_12ax7_jcm800_preamp.json", err)) {
            std::cerr << "FAIL: Engine slot load failed: " << err << "\n";
            return 1;
        }
        std::vector<float> cab_ir(128, 0.0f);
        cab_ir[0] = 0.8f;
        cab_ir[1] = -0.25f;
        if (!engine.ir_convolver().load_impulse(std::move(cab_ir), 48000, err)) {
            std::cerr << "FAIL: IR load failed: " << err << "\n";
            return 1;
        }

        std::array<float, 64> in_buf{};
        std::array<float, 128> out_buf{};
        for (std::size_t i = 0; i < 64; ++i) {
            in_buf[i] = 0.2f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(i) / 48000.0f);
        }
        // Warmup one block so FFTConvolver / internal state is steady
        engine.wav_recorder().start_recording(48000.0);
        engine.di_looper().start_recording();
        engine.set_ab_auto_level(true);
        engine.spice_slot(0).set_probe_node(1);
        engine.spice_slot(0).set_battery_sag(6.2f, 95.0f);
        engine.trigger_continuity_beep();
        engine.process_duplex(in_buf.data(), 1, out_buf.data(), 2, 64);

        SpectrumAnalyzer::SpectrumSnapshot snap{};
        ProbeSnapshot probe_snap{};
        {
            ScopedRtNoAllocGuard guard;
            engine.spice_slot(0).set_pot_position(0, 0.72f);
            engine.spice_slot(1).set_pot_position(0, 0.65f);
            engine.spice_slot(0).set_battery_sag(5.8f, 120.0f);
            engine.set_spice_slot_bypass(2, true);
            engine.trigger_continuity_beep();
            for (int b = 0; b < 8; ++b) {
                engine.process_duplex(in_buf.data(), 1, out_buf.data(), 2, 64);
            }
            engine.di_looper().stop_recording_and_play();
            engine.process_duplex(in_buf.data(), 1, out_buf.data(), 2, 64);
            engine.spice_slot(0).get_probe_snapshot(probe_snap);
            engine.spectrum_analyzer().compute_snapshot(48000.0, snap);
            (void)engine.tuner().analyze(48000.0);

            if (g_trapped_new_calls != 0) {
                std::cerr << "FAIL: Audio callback / Looper / Probe / Beep / Tuner allocated heap memory ("
                          << g_trapped_new_calls << " operator new calls)!\n";
                return 1;
            }
        }
        engine.di_looper().clear();
        engine.wav_recorder().stop_recording();
    }

    // -------------------------------------------------------------------------
    // 2. Windowed-Sinc Cabinet IR Resampler HF Fidelity & Sample-Rate Loudness Invariance
    // -------------------------------------------------------------------------
    {
        // Build a continuous band-limited impulse h(t) = exp(-t/4ms) * cos(2*pi*7000*t)
        // sampled at 44.1 kHz, 48 kHz, and 96 kHz, then verify all three convolve an 7 kHz
        // test tone at 48 kHz with consistent treble energy (no linear-interp HF droop!).
        auto make_ir_at_rate = [](std::uint32_t sr) {
            const std::size_t len = static_cast<std::size_t>(0.020 * sr); // 20 ms
            std::vector<float> ir(len);
            for (std::size_t n = 0; n < len; ++n) {
                const double t = static_cast<double>(n) / static_cast<double>(sr);
                ir[n] = static_cast<float>(std::exp(-t / 0.003) * std::cos(6.28318530718 * 6500.0 * t));
            }
            return ir;
        };

        auto measure_ir_rms_at_48k = [](std::vector<float> ir_samples, std::uint32_t ir_sr) -> double {
            IrConvolver conv;
            conv.prepare(48000.0);
            std::string err;
            if (!conv.load_impulse(std::move(ir_samples), ir_sr, err)) {
                return -1.0;
            }
            conv.prepare(48000.0);
            std::array<float, 256> blk{};
            double sum_sq = 0.0;
            std::size_t cnt = 0;
            for (int b = 0; b < 16; ++b) {
                for (int i = 0; i < 256; ++i) {
                    const double t = static_cast<double>(b * 256 + i) / 48000.0;
                    blk[static_cast<std::size_t>(i)] = static_cast<float>(0.25 * std::sin(6.28318530718 * 6500.0 * t));
                }
                conv.process_mono_in_place(blk.data(), 256, 48000.0);
                if (b >= 8) {
                    for (float s : blk) {
                        sum_sq += static_cast<double>(s) * static_cast<double>(s);
                        ++cnt;
                    }
                }
            }
            return std::sqrt(sum_sq / static_cast<double>(cnt));
        };

        const double rms_48 = measure_ir_rms_at_48k(make_ir_at_rate(48000), 48000);
        const double rms_44 = measure_ir_rms_at_48k(make_ir_at_rate(44100), 44100);
        const double rms_96 = measure_ir_rms_at_48k(make_ir_at_rate(96000), 96000);
        if (!(rms_48 > 0.01 && rms_44 > 0.01 && rms_96 > 0.01)) {
            std::cerr << "FAIL: Windowed-sinc IR resampler produced silent output\n";
            return 1;
        }
        const double diff_44_db = std::fabs(20.0 * std::log10(rms_44 / rms_48));
        const double diff_96_db = std::fabs(20.0 * std::log10(rms_96 / rms_48));
        if (diff_44_db > 0.75 || diff_96_db > 0.75) {
            std::cerr << "FAIL: IR sinc resampler HF/loudness drift too large (44.1k diff="
                      << diff_44_db << " dB, 96k diff=" << diff_96_db << " dB)\n";
            return 1;
        }
    }

    // -------------------------------------------------------------------------
    // 3. Fuzz & Malformed JSON Netlist Regression Suite (LLM / User Corrupted Inputs)
    // -------------------------------------------------------------------------
    {
        const char* malformed_inputs[] = {
            "",
            "null",
            "[]",
            "12345",
            "\"just a string\"",
            "{{{",
            R"({"input_node": null, "output_node": "out", "components": []})",
            R"({"input_node": "in", "output_node": "in", "components": []})",
            R"({"input_node": "in", "output_node": "out", "supply_voltage": 1e309, "components": []})",
            R"({"input_node": "in", "output_node": "out", "components": [{"id": "R1", "type": "R", "value": "0", "pins": ["in", "0"]}]})",
            R"({"input_node": "in", "output_node": "out", "components": [{"id": "R1", "type": "R", "value": "NaN", "pins": ["in", "0"]}]})",
            R"({"input_node": "in", "output_node": "out", "components": [{"id": "C1", "type": "C", "value": "-47nF", "pins": ["in", "0"]}]})",
            R"({"input_node": "in", "output_node": "out", "components": [{"id": "Q1", "type": "BJT", "pins": {"c": "in"}}]})",
            R"({"input_node": "in", "output_node": "out", "components": [{"id": "V1", "type": "Triode", "pins": {"p": "out", "g": "in"}}]})",
            // Shorted input to ground / singular topology check
            R"({"input_node": "in", "output_node": "out", "components": [
                {"id": "R1", "type": "R", "value": "10k", "pins": ["in", "in"]},
                {"id": "R2", "type": "R", "value": "10k", "pins": ["out", "0"]}
            ]})",
        };

        for (const char* bad : malformed_inputs) {
            CircuitNetlist net;
            std::string err;
            if (parse_netlist_json(bad, net, err)) {
                CircuitSolver solver;
                (void)solver.build(net, 48000.0, err);
            }
        }

        // Deterministic PRNG byte-corruption fuzzer over a real complex preset
        const std::string seed_json = R"({
            "format_version": 1, "name": "FuzzSeed", "supply_voltage": 9.0,
            "input_node": "in", "output_node": "out",
            "components": [
                {"id": "R1", "type": "R", "value": "10k", "pins": {"a": "in", "b": "n1"}},
                {"id": "D1", "type": "Diode", "model": "1N4148", "pins": {"anode": "n1", "cathode": "0"}},
                {"id": "C1", "type": "C", "value": "47nF", "pins": {"a": "n1", "b": "out"}},
                {"id": "R2", "type": "R", "value": "100k", "pins": {"a": "out", "b": "0"}}
            ]
        })";
        std::mt19937 rng(0x70AE621DU);
        for (int iter = 0; iter < 300; ++iter) {
            std::string mutated = seed_json;
            const int edits = 1 + static_cast<int>(rng() % 4);
            for (int e = 0; e < edits && !mutated.empty(); ++e) {
                const std::size_t pos = rng() % mutated.size();
                const int op = static_cast<int>(rng() % 3);
                if (op == 0) {
                    mutated[pos] = static_cast<char>(rng() & 0xFF);
                } else if (op == 1) {
                    mutated.erase(pos, std::min<std::size_t>(mutated.size() - pos, 1 + (rng() % 8)));
                } else {
                    mutated.insert(pos, 1, static_cast<char>(' ' + (rng() % 95)));
                }
            }
            CircuitNetlist net;
            std::string err;
            if (parse_netlist_json(mutated, net, err)) {
                CircuitSolver solver;
                if (solver.build(net, 48000.0, err)) {
                    const double y = solver.process_sample(0.25);
                    if (!std::isfinite(y)) {
                        std::cerr << "FAIL: Mutated netlist produced non-finite sample!\n";
                        return 1;
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 4. All 26 Built-in Presets: Zero-Alloc Verification + 48 kHz / 64-Sample CPU Benchmark
    // -------------------------------------------------------------------------
    {
        constexpr double kSr = 48000.0;
        constexpr std::uint32_t kBlock = 64;
        constexpr std::uint32_t kBenchBlocks = 750; // 1.0 second of 48 kHz audio (48,000 frames = 96,000 OS frames)

        std::vector<float> test_sig(kBenchBlocks * kBlock);
        for (std::size_t i = 0; i < test_sig.size(); ++i) {
            const double t = static_cast<double>(i) / kSr;
            if (t < 0.20 || t > 0.85) {
                test_sig[i] = 0.0f;
            } else {
                const double env = std::exp(-2.2 * (t - 0.20));
                test_sig[i] = static_cast<float>(0.40 * env * (
                    0.6 * std::sin(6.28318530718 * 110.0 * t) +
                    0.4 * std::sin(6.28318530718 * 220.0 * t)));
            }
        }

        std::array<float, kBlock> work{};
        double total_ms = 0.0;
        double peak_pct = 0.0;
        std::string slowest;

        std::printf("\n=== 26-Preset Real-Time SPICE Benchmark (48 kHz / 64-sample blocks, 2x OS) ===\n");
        std::printf("%-34s | %8s | %8s\n", "Preset", "1s Audio", "RT CPU %");
        std::printf("-----------------------------------+----------+---------\n");

        for (const auto& path : preset_files) {
            SpiceProcessor proc;
            proc.prepare(kSr);
            std::string err;
            if (!proc.load_from_file(path, err)) {
                std::cerr << "FAIL: Benchmark load failed for " << path.string() << ": " << err << "\n";
                return 1;
            }

            // Warmup + strict zero-malloc check per preset (including live knob motion!)
            std::copy_n(test_sig.data() + 200 * kBlock, kBlock, work.data());
            const bool has_pots = !proc.info().pots.empty();
            {
                ScopedRtNoAllocGuard guard;
                if (has_pots) {
                    proc.set_pot_position(0, 0.62f);
                }
                proc.process_mono_in_place(work.data(), kBlock, kSr);
                if (g_trapped_new_calls != 0) {
                    std::cerr << "FAIL: Preset " << path.stem().string() << " allocated heap memory in RT!\n";
                    return 1;
                }
            }

            const auto t0 = std::chrono::steady_clock::now();
            for (std::uint32_t b = 0; b < kBenchBlocks; ++b) {
                std::copy_n(test_sig.data() + b * kBlock, kBlock, work.data());
                proc.process_mono_in_place(work.data(), kBlock, kSr);
                for (float s : work) {
                    if (!std::isfinite(s)) {
                        std::cerr << "FAIL: Non-finite output in benchmark for " << path.stem().string() << "\n";
                        return 1;
                    }
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            const double rt_pct = (ms / 1000.0) * 100.0;
            total_ms += ms;
            if (rt_pct > peak_pct) {
                peak_pct = rt_pct;
                slowest = path.stem().string();
            }
            std::printf("%-34s | %6.2fms | %6.2f%%\n", path.stem().string().c_str(), ms, rt_pct);
        }

        const double avg_pct = total_ms / static_cast<double>(preset_files.size()) / 10.0;
        std::printf("-----------------------------------+----------+---------\n");
        std::printf("ALL %zu PRESETS PASS (0 heap allocs) | Avg CPU: %.2f%% | Peak CPU: %.2f%% (%s)\n\n",
                    preset_files.size(), avg_pct, peak_pct, slowest.c_str());

        if (peak_pct > 75.0) {
            std::cerr << "FAIL: Slowest preset exceeded 75% real-time CPU budget (" << peak_pct << "%)\n";
            return 1;
        }
    }

    std::cout << "spice_rt_safety_and_bench_tests PASSED\n";
    return 0;
}
