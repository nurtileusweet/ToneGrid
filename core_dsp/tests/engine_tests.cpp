#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "tonegrid/dsp/builtin_irs.hpp"
#include "tonegrid/dsp/di_library.hpp"
#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/dsp/spice/circuit_analyzer.hpp"
#include "tonegrid/dsp/spice/tone_matcher.hpp"

namespace {

bool approx_equal(float a, float b, float eps = 1.0e-4f) {
    return std::fabs(a - b) <= eps;
}

} // namespace

int main() {
    using namespace tonegrid::dsp;

    Engine engine;
    engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});

    // 1. Channel 1 bypass pass-through (mono -> stereo)
    constexpr std::uint32_t kFrames = 4;
    const std::array<float, kFrames * 2> stereo_in = {
        0.5f, -0.25f,
        -0.5f, 0.25f,
        0.5f, -0.25f,
        -0.5f, 0.25f,
    };
    std::array<float, kFrames * 2> stereo_out{};

    engine.set_input_channel_mode(InputChannelMode::Channel1);
    engine.set_bypass_monitoring(true);
    engine.process_duplex(stereo_in.data(), 2, stereo_out.data(), 2, kFrames);

    for (std::uint32_t i = 0; i < kFrames; ++i) {
        const float expected = stereo_in[i * 2];
        if (!approx_equal(stereo_out[i * 2], expected) ||
            !approx_equal(stereo_out[i * 2 + 1], expected)) {
            std::cerr << "FAIL: Channel1 bypass mismatch at frame " << i << "\n";
            return 1;
        }
    }

    const auto in_meter = engine.input_meter();
    const auto out_meter = engine.output_meter();
    if (!approx_equal(in_meter.peak_linear, 0.5f) || !approx_equal(out_meter.peak_linear, 0.5f)) {
        std::cerr << "FAIL: Meter peak mismatch: in=" << in_meter.peak_linear
                  << " out=" << out_meter.peak_linear << "\n";
        return 1;
    }

    // 2. Channel 2 extraction + Bypass disabled (mute output, keep input metering)
    engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
    engine.set_input_channel_mode(InputChannelMode::Channel2);
    engine.set_bypass_monitoring(false);
    engine.process_duplex(stereo_in.data(), 2, stereo_out.data(), 2, kFrames);

    for (float s : stereo_out) {
        if (!approx_equal(s, 0.0f)) {
            std::cerr << "FAIL: Output should be muted when bypass monitoring is off\n";
            return 1;
        }
    }
    if (!approx_equal(engine.input_meter().peak_linear, 0.25f)) {
        std::cerr << "FAIL: Channel2 input peak mismatch\n";
        return 1;
    }

    // 3. Clip indicator latch & clear + NaN sanitization
    engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
    engine.set_input_channel_mode(InputChannelMode::Channel1);
    engine.set_bypass_monitoring(true);
    const std::array<float, 4> clip_in = {
        1.0f,
        std::numeric_limits<float>::quiet_NaN(),
        -0.1f,
        std::numeric_limits<float>::infinity(),
    };
    std::array<float, 4> clip_out{};
    engine.process_duplex(clip_in.data(), 1, clip_out.data(), 1, 4);

    if (!engine.input_meter().clipped || !engine.output_meter().clipped) {
        std::cerr << "FAIL: Clip indicator did not latch\n";
        return 1;
    }
    if (!std::isfinite(clip_out[1]) || !std::isfinite(clip_out[3])) {
        std::cerr << "FAIL: Non-finite samples were not sanitized\n";
        return 1;
    }
    engine.clear_clip_indicators();
    if (engine.input_meter().clipped || engine.output_meter().clipped) {
        std::cerr << "FAIL: Clip indicator did not clear\n";
        return 1;
    }

    // 4. DI Player: looping, pause/resume, non-looping end-of-clip stop
    auto clip1 = std::make_unique<DiClip>();
    clip1->sample_rate = 48000;
    clip1->samples = {0.1f, 0.2f, 0.3f, 0.4f};

    engine.set_signal_source(SignalSource::DiFile);
    engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
    engine.set_bypass_monitoring(true);
    engine.di_player().load_clip(std::move(clip1));
    engine.di_player().set_looping(true);
    engine.di_player().play();

    std::array<float, 8> di_out{};
    engine.process_duplex(nullptr, 0, di_out.data(), 1, 8);
    const std::array<float, 8> expected_loop = {0.1f, 0.2f, 0.3f, 0.4f, 0.1f, 0.2f, 0.3f, 0.4f};
    for (std::size_t i = 0; i < di_out.size(); ++i) {
        if (!approx_equal(di_out[i], expected_loop[i])) {
            std::cerr << "FAIL: DI loop mismatch at " << i << ": got " << di_out[i]
                      << " expected " << expected_loop[i] << "\n";
            return 1;
        }
    }

    // Pause outputs silence
    engine.di_player().pause();
    engine.process_duplex(nullptr, 0, di_out.data(), 1, 4);
    for (std::size_t i = 0; i < 4; ++i) {
        if (!approx_equal(di_out[i], 0.0f)) {
            std::cerr << "FAIL: DI pause did not output silence\n";
            return 1;
        }
    }

    // Non-looping stops automatically at end of clip
    engine.di_player().stop();
    engine.di_player().set_looping(false);
    engine.di_player().play();
    engine.process_duplex(nullptr, 0, di_out.data(), 1, 6);
    if (engine.di_player().is_playing()) {
        std::cerr << "FAIL: Non-looping DI clip should stop at end\n";
        return 1;
    }
    if (!approx_equal(di_out[3], 0.4f) || !approx_equal(di_out[4], 0.0f) || !approx_equal(di_out[5], 0.0f)) {
        std::cerr << "FAIL: Non-looping tail mismatch\n";
        return 1;
    }

    // 5. Resampling check (24 kHz clip on 48 kHz engine -> 0.5 step linear interpolation)
    auto clip2 = std::make_unique<DiClip>();
    clip2->sample_rate = 24000;
    clip2->samples = {0.0f, 1.0f, 0.0f, -1.0f};
    engine.di_player().load_clip(std::move(clip2));
    engine.di_player().set_looping(true);
    engine.di_player().play();
    std::array<float, 4> resampled{};
    engine.process_duplex(nullptr, 0, resampled.data(), 1, 4);
    if (!approx_equal(resampled[0], 0.0f) || !approx_equal(resampled[1], 0.5f) ||
        !approx_equal(resampled[2], 1.0f) || !approx_equal(resampled[3], 0.5f)) {
        std::cerr << "FAIL: DI resampling mismatch\n";
        return 1;
    }

    // 6. Live switch DI File -> Live Guitar mid-stream + retired clip reclamation
    engine.set_signal_source(SignalSource::LiveGuitar);
    const std::vector<float> live_buf(256, 0.75f);
    std::vector<float> mixed_out(256, 0.0f);
    engine.process_duplex(live_buf.data(), 1, mixed_out.data(), 1, 256);
    engine.process_duplex(live_buf.data(), 1, mixed_out.data(), 1, 256);
    if (!approx_equal(mixed_out.back(), 0.75f)) {
        std::cerr << "FAIL: Source switch to LiveGuitar did not settle to live signal\n";
        return 1;
    }
    engine.di_player().reclaim_retired();

    // 7. Null buffers should never crash
    engine.process_duplex(nullptr, 0, nullptr, 0, 64);

#ifdef TONEGRID_NAM_EXAMPLE_MODELS_DIR
    // 8. Real NeuralAmpModelerCore integration test (WaveNet + LSTM hot-swap + unload)
    {
        const std::filesystem::path models_dir(TONEGRID_NAM_EXAMPLE_MODELS_DIR);
        const std::filesystem::path wavenet_path = models_dir / "wavenet.nam";
        const std::filesystem::path lstm_path = models_dir / "lstm.nam";

        Engine nam_engine;
        nam_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        nam_engine.set_signal_source(SignalSource::LiveGuitar);
        nam_engine.set_bypass_monitoring(true);

        std::string err;
        if (!nam_engine.nam_processor().load_from_file(wavenet_path, err)) {
            std::cerr << "FAIL: Could not load wavenet.nam: " << err << "\n";
            return 1;
        }

        const auto info1 = nam_engine.nam_processor().info();
        if (!info1.loaded || info1.input_channels < 1 || info1.output_channels < 1) {
            std::cerr << "FAIL: Invalid NAM model info after loading wavenet.nam\n";
            return 1;
        }

        // Feed 1 kHz sine wave (0.25 amplitude) through NAM WaveNet model
        constexpr std::uint32_t kTestFrames = 256;
        std::vector<float> dry_in(kTestFrames);
        std::vector<float> nam_out(kTestFrames * 2, 0.0f);
        for (std::uint32_t i = 0; i < kTestFrames; ++i) {
            dry_in[i] = 0.25f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / 48000.0f);
        }

        nam_engine.process_duplex(dry_in.data(), 1, nam_out.data(), 2, kTestFrames);

        float max_diff = 0.0f;
        float max_abs = 0.0f;
        for (std::uint32_t i = 0; i < kTestFrames; ++i) {
            const float y_l = nam_out[i * 2];
            const float y_r = nam_out[i * 2 + 1];
            if (!std::isfinite(y_l) || !std::isfinite(y_r) || !approx_equal(y_l, y_r)) {
                std::cerr << "FAIL: Invalid/mismatched NAM output at frame " << i << "\n";
                return 1;
            }
            max_abs = std::max(max_abs, std::fabs(y_l));
            max_diff = std::max(max_diff, std::fabs(y_l - dry_in[i]));
        }
        if (max_abs < 1.0e-5f || max_diff < 1.0e-5f) {
            std::cerr << "FAIL: NAM WaveNet output looks silent or unchanged (max_abs="
                      << max_abs << ", max_diff=" << max_diff << ")\n";
            return 1;
        }

        // Hot-swap to LSTM model and process two blocks so retired WaveNet can be reclaimed
        if (std::filesystem::exists(lstm_path)) {
            if (!nam_engine.nam_processor().load_from_file(lstm_path, err)) {
                std::cerr << "FAIL: Could not load lstm.nam: " << err << "\n";
                return 1;
            }
            nam_engine.process_duplex(dry_in.data(), 1, nam_out.data(), 2, kTestFrames);
            nam_engine.process_duplex(dry_in.data(), 1, nam_out.data(), 2, kTestFrames);
            nam_engine.nam_processor().reclaim_retired();
        }

        // Unload returns cleanly to dry pass-through (after 5ms anti-click ramp settles)
        nam_engine.nam_processor().unload();
        nam_engine.process_duplex(dry_in.data(), 1, nam_out.data(), 2, kTestFrames);
        nam_engine.process_duplex(dry_in.data(), 1, nam_out.data(), 2, kTestFrames);
        for (std::uint32_t i = 0; i < kTestFrames; ++i) {
            if (!approx_equal(nam_out[i * 2], dry_in[i])) {
                std::cerr << "FAIL: Unloaded NAM should pass dry signal through\n";
                return 1;
            }
        }
        nam_engine.nam_processor().reclaim_all_stopped();
    }
#endif

    // 9. Cabinet IR Convolver unit tests (Dirac delta, delay+gain, 2-tap FIR, full DI -> NAM -> IR chain)
    {
        Engine ir_engine;
        ir_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        ir_engine.set_signal_source(SignalSource::LiveGuitar);
        ir_engine.set_bypass_monitoring(true);

        // 9a. Delayed + scaled impulse: h = [0, 0, 0, 0.5] (prepare() settles anti-click ramp)
        std::string err;
        if (!ir_engine.ir_convolver().load_impulse({0.0f, 0.0f, 0.0f, 0.5f}, 48000, err)) {
            std::cerr << "FAIL: Could not load test IR: " << err << "\n";
            return 1;
        }
        ir_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});

        const std::array<float, 8> x = {1.0f, -0.5f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        std::array<float, 8> y{};
        ir_engine.process_duplex(x.data(), 1, y.data(), 1, 8);

        const std::array<float, 8> expected_delay = {0.0f, 0.0f, 0.0f, 0.5f, -0.25f, 0.125f, 0.0f, 0.0f};
        for (std::size_t i = 0; i < 8; ++i) {
            if (!approx_equal(y[i], expected_delay[i], 1.0e-3f)) {
                std::cerr << "FAIL: IR delayed impulse mismatch at " << i << ": got " << y[i]
                          << " expected " << expected_delay[i] << "\n";
                return 1;
            }
        }

        // 9b. 2-tap FIR low-pass: h = [0.5, 0.5]
        if (!ir_engine.ir_convolver().load_impulse({0.5f, 0.5f}, 48000, err)) {
            std::cerr << "FAIL: Could not load 2-tap FIR IR: " << err << "\n";
            return 1;
        }
        ir_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        const std::array<float, 4> step_in = {1.0f, 1.0f, 1.0f, 1.0f};
        std::array<float, 4> step_out{};
        ir_engine.process_duplex(step_in.data(), 1, step_out.data(), 1, 4);
        if (!approx_equal(step_out[0], 0.5f, 1.0e-3f) ||
            !approx_equal(step_out[1], 1.0f, 1.0e-3f) ||
            !approx_equal(step_out[2], 1.0f, 1.0e-3f) ||
            !approx_equal(step_out[3], 1.0f, 1.0e-3f)) {
            std::cerr << "FAIL: IR 2-tap FIR mismatch\n";
            return 1;
        }

        // 9c. Unload restores dry signal + epoch reclamation
        ir_engine.process_duplex(step_in.data(), 1, step_out.data(), 1, 4);
        ir_engine.ir_convolver().reclaim_retired();
        ir_engine.ir_convolver().unload();
        std::vector<float> settle_buf(512, 0.0f);
        ir_engine.process_duplex(settle_buf.data(), 1, settle_buf.data(), 1, 512);
        ir_engine.process_duplex(x.data(), 1, y.data(), 1, 8);
        for (std::size_t i = 0; i < 8; ++i) {
            if (!approx_equal(y[i], x[i])) {
                std::cerr << "FAIL: Unloaded IR should pass dry signal through\n";
                return 1;
            }
        }

#ifdef TONEGRID_NAM_EXAMPLE_MODELS_DIR
        // 9d. Full chain: DI -> NAM -> IR
        const std::filesystem::path wavenet_path =
            std::filesystem::path(TONEGRID_NAM_EXAMPLE_MODELS_DIR) / "wavenet.nam";
        auto di_clip = std::make_unique<DiClip>();
        di_clip->sample_rate = 48000;
        di_clip->samples.resize(512);
        for (std::size_t i = 0; i < di_clip->samples.size(); ++i) {
            di_clip->samples[i] =
                0.3f * std::sin(2.0f * 3.14159265f * 220.0f * static_cast<float>(i) / 48000.0f);
        }

        ir_engine.set_signal_source(SignalSource::DiFile);
        ir_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        ir_engine.di_player().load_clip(std::move(di_clip));
        ir_engine.di_player().play();

        if (!ir_engine.nam_processor().load_from_file(wavenet_path, err)) {
            std::cerr << "FAIL: DI->NAM->IR could not load wavenet.nam: " << err << "\n";
            return 1;
        }
        // Synthetic exponentially decaying cabinet-like impulse response (64 samples)
        std::vector<float> cab_ir(64, 0.0f);
        for (std::size_t i = 0; i < cab_ir.size(); ++i) {
            cab_ir[i] = 0.4f * std::exp(-static_cast<float>(i) / 12.0f) *
                        std::cos(0.35f * static_cast<float>(i));
        }
        if (!ir_engine.ir_convolver().load_impulse(std::move(cab_ir), 48000, err)) {
            std::cerr << "FAIL: DI->NAM->IR could not load cab IR: " << err << "\n";
            return 1;
        }

        std::vector<float> stack_out(512 * 2, 0.0f);
        ir_engine.process_duplex(nullptr, 0, stack_out.data(), 2, 512);
        float stack_peak = 0.0f;
        for (float s : stack_out) {
            if (!std::isfinite(s)) {
                std::cerr << "FAIL: DI->NAM->IR produced non-finite output\n";
                return 1;
            }
            stack_peak = std::max(stack_peak, std::fabs(s));
        }
        if (stack_peak < 1.0e-5f) {
            std::cerr << "FAIL: DI->NAM->IR output is silent\n";
            return 1;
        }
#endif
    }

    // 10. Step 2.3: Smoothed Input/Output Gain, NAM/IR Bypass toggles, and concurrent background hot-swap
    {
        Engine gain_engine;
        gain_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        gain_engine.set_signal_source(SignalSource::LiveGuitar);
        gain_engine.set_bypass_monitoring(true);

        // +6.0206 dB input gain -> ~2.0x; -6.0206 dB output gain -> ~0.5x (net ~1.0x)
        gain_engine.set_input_gain_db(6.0206f);
        gain_engine.set_output_gain_db(0.0f);
        const std::vector<float> dc_in(1024, 0.25f);
        std::vector<float> dc_out(1024, 0.0f);
        gain_engine.process_duplex(dc_in.data(), 1, dc_out.data(), 1, 1024);
        if (!approx_equal(dc_out.back(), 0.5f, 1.0e-2f)) {
            std::cerr << "FAIL: Input gain +6 dB did not settle near 0.5 (got " << dc_out.back() << ")\n";
            return 1;
        }

        gain_engine.set_output_gain_db(-6.0206f);
        gain_engine.process_duplex(dc_in.data(), 1, dc_out.data(), 1, 1024);
        if (!approx_equal(dc_out.back(), 0.25f, 1.0e-2f)) {
            std::cerr << "FAIL: Output gain -6 dB did not settle near 0.25 (got " << dc_out.back() << ")\n";
            return 1;
        }

        // IR Bypass ON skips convolution completely; OFF engages IR smoothly
        std::string err;
        if (!gain_engine.ir_convolver().load_impulse({0.25f}, 48000, err)) {
            std::cerr << "FAIL: Could not load gain-scaling IR\n";
            return 1;
        }
        gain_engine.set_input_gain_db(0.0f);
        gain_engine.set_output_gain_db(0.0f);
        gain_engine.set_ir_bypass(true);
        gain_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        gain_engine.process_duplex(dc_in.data(), 1, dc_out.data(), 1, 1024);
        if (!approx_equal(dc_out.back(), 0.25f, 1.0e-3f)) {
            std::cerr << "FAIL: IR Bypass ON did not pass dry signal (got " << dc_out.back() << ")\n";
            return 1;
        }
        gain_engine.set_ir_bypass(false);
        gain_engine.process_duplex(dc_in.data(), 1, dc_out.data(), 1, 1024);
        if (!approx_equal(dc_out.back(), 0.0625f, 1.0e-3f)) {
            std::cerr << "FAIL: IR Bypass OFF did not engage IR (got " << dc_out.back() << ")\n";
            return 1;
        }

#ifdef TONEGRID_NAM_EXAMPLE_MODELS_DIR
        // Concurrent audio processing + off-thread NAM/IR preparation & lock-free hot-swap
        const std::filesystem::path wavenet_path =
            std::filesystem::path(TONEGRID_NAM_EXAMPLE_MODELS_DIR) / "wavenet.nam";
        const std::filesystem::path lstm_path =
            std::filesystem::path(TONEGRID_NAM_EXAMPLE_MODELS_DIR) / "lstm.nam";

        Engine rt_engine;
        rt_engine.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 128});
        rt_engine.set_signal_source(SignalSource::LiveGuitar);
        rt_engine.set_bypass_monitoring(true);

        std::atomic<bool> stop_audio{false};
        std::atomic<bool> audio_had_nan{false};
        std::thread audio_thread([&]() {
            std::array<float, 128> in_block{};
            std::array<float, 256> out_block{};
            float phase = 0.0f;
            while (!stop_audio.load(std::memory_order_relaxed)) {
                for (float& s : in_block) {
                    s = 0.2f * std::sin(phase);
                    phase += 2.0f * 3.14159265f * 440.0f / 48000.0f;
                    if (phase > 6.2831853f) phase -= 6.2831853f;
                }
                rt_engine.process_duplex(in_block.data(), 1, out_block.data(), 2, 128);
                for (float s : out_block) {
                    if (!std::isfinite(s)) {
                        audio_had_nan.store(true, std::memory_order_relaxed);
                    }
                }
            }
        });

        NamProcessor::PreparedModel m1;
        NamProcessor::PreparedModel m2;
        IrConvolver::PreparedIr ir1;
        if (!NamProcessor::prepare_from_file(wavenet_path, 48000.0, m1, err) ||
            !NamProcessor::prepare_from_file(lstm_path, 48000.0, m2, err) ||
            !IrConvolver::prepare_impulse({0.5f, 0.25f, 0.125f}, 48000, 48000.0, ir1, err)) {
            stop_audio.store(true, std::memory_order_relaxed);
            audio_thread.join();
            std::cerr << "FAIL: Off-thread prepare failed: " << err << "\n";
            return 1;
        }

        rt_engine.nam_processor().install_prepared(std::move(m1));
        rt_engine.ir_convolver().install_prepared(std::move(ir1));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        rt_engine.set_nam_bypass(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        rt_engine.nam_processor().install_prepared(std::move(m2));
        rt_engine.set_nam_bypass(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        rt_engine.nam_processor().reclaim_retired();
        rt_engine.ir_convolver().reclaim_retired();

        stop_audio.store(true, std::memory_order_relaxed);
        audio_thread.join();

        if (audio_had_nan.load(std::memory_order_relaxed)) {
            std::cerr << "FAIL: Concurrent hot-swap produced NaN/Inf in audio thread\n";
            return 1;
        }
#endif
    }

    // 11. Phase 5 (Steps 5.1, 5.2, 5.3): Built-in DI Library auto-leveling, A/B sync switch, FFT Analyzer
    {
        // 11a. All 4 built-in DI presets generate finite, auto-leveled (-18 dBFS RMS) clips
        for (const auto& info : builtin_di_presets()) {
            auto clip = generate_builtin_di_clip(info.preset, 48000);
            if (!clip || clip->samples.size() != 48000 * 4) {
                std::cerr << "FAIL: Built-in DI preset generation failed for " << info.name << "\n";
                return 1;
            }
            double sum_sq = 0.0;
            for (float s : clip->samples) {
                if (!std::isfinite(s)) {
                    std::cerr << "FAIL: Built-in DI preset has NaN\n";
                    return 1;
                }
                sum_sq += static_cast<double>(s) * static_cast<double>(s);
            }
            const float rms_db = linear_to_dbfs(std::sqrt(static_cast<float>(sum_sq / clip->samples.size())));
            if (rms_db < -24.0f || rms_db > -12.0f) {
                std::cerr << "FAIL: Built-in DI auto-leveling out of range (" << rms_db << " dBFS)\n";
                return 1;
            }
        }

        // 11b. Synchronized A/B switch + Dual-trace FFT spectrum analyzer
        Engine ab_eng;
        ab_eng.set_signal_source(SignalSource::DiFile);
        ab_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        ab_eng.set_bypass_monitoring(true);

        // DI = 200 Hz sine (low), Reference = 4000 Hz sine (treble)
        auto di = std::make_unique<DiClip>();
        auto ref = std::make_unique<DiClip>();
        di->sample_rate = 48000;
        ref->sample_rate = 48000;
        di->samples.resize(4096);
        ref->samples.resize(4096);
        for (std::size_t i = 0; i < 4096; ++i) {
            di->samples[i] = 0.3f * std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
            ref->samples[i] = 0.3f * std::sin(2.0f * 3.14159265f * 4000.0f * static_cast<float>(i) / 48000.0f);
        }
        ab_eng.di_player().load_clip(std::move(di));
        ab_eng.di_player().load_reference_clip(std::move(ref));
        ab_eng.di_player().play();

        std::vector<float> out_ab(2048, 0.0f);
        ab_eng.set_ab_mode(AbMonitorMode::YourCircuit);
        ab_eng.process_duplex(nullptr, 0, out_ab.data(), 1, 2048);

        SpectrumAnalyzer::SpectrumSnapshot snap{};
        ab_eng.spectrum_analyzer().compute_snapshot(48000.0, snap);
        if (!snap.has_reference_signal) {
            std::cerr << "FAIL: SpectrumAnalyzer did not detect reference signal\n";
            return 1;
        }
        // Low-Mid band (150-400 Hz) should have circuit >> reference (+delta)
        // Treble band (3.5-8 kHz) should have circuit << reference (-delta)
        if (!(snap.bands[1].delta_db > 15.0f && snap.bands[4].delta_db < -15.0f)) {
            std::cerr << "FAIL: FFT band delta mismatch (Low-Mid delta=" << snap.bands[1].delta_db
                      << " dB, Treble delta=" << snap.bands[4].delta_db << " dB)\n";
            return 1;
        }

        // Switch to ReferencePedal and verify output transitions cleanly without NaN
        ab_eng.set_ab_mode(AbMonitorMode::ReferencePedal);
        ab_eng.process_duplex(nullptr, 0, out_ab.data(), 1, 512);
        for (float s : out_ab) {
            if (!std::isfinite(s)) {
                std::cerr << "FAIL: A/B switch produced NaN\n";
                return 1;
            }
        }
    }

    // 14. End-of-chain Noise Gate: passes loud note transparently, clamps low-level hiss cleanly
    {
        Engine gate_eng;
        gate_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        gate_eng.set_signal_source(SignalSource::LiveGuitar);
        gate_eng.set_bypass_monitoring(true);

        auto& gate = gate_eng.noise_gate();
        gate.set_enabled(true);
        gate.set_threshold_db(-40.0f);
        gate.set_attack_ms(1.0f);
        gate.set_hold_ms(20.0f);
        gate.set_release_ms(40.0f);
        gate.set_hysteresis_db(4.0f);

        std::vector<float> in_blk(256, 0.0f);
        std::vector<float> out_blk(256, 0.0f);

        // 14a. Feed loud guitar note (-12 dBFS = 0.25 peak): gate must stay open (> 95% pass-through)
        float loud_peak = 0.0f;
        for (int b = 0; b < 10; ++b) {
            for (int i = 0; i < 256; ++i) {
                in_blk[static_cast<std::size_t>(i)] =
                    0.25f * std::sin(2.0f * 3.14159265f * 330.0f * static_cast<float>(b * 256 + i) / 48000.0f);
            }
            gate_eng.process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
            if (b == 9) {
                for (float s : out_blk) loud_peak = std::max(loud_peak, std::fabs(s));
            }
        }
        if (!(loud_peak > 0.23f && gate.is_open())) {
            std::cerr << "FAIL: NoiseGate attenuated loud guitar signal (peak=" << loud_peak << ")\n";
            return 1;
        }

        // 14b. Feed quiet pickup hiss (-60 dBFS = 0.001 peak) for ~300 ms: gate must close & suppress > 40 dB
        float quiet_peak = 0.0f;
        for (int b = 0; b < 60; ++b) {
            for (int i = 0; i < 256; ++i) {
                in_blk[static_cast<std::size_t>(i)] =
                    0.001f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(b * 256 + i) / 48000.0f);
            }
            gate_eng.process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
            if (b == 59) {
                for (float s : out_blk) quiet_peak = std::max(quiet_peak, std::fabs(s));
            }
        }
        if (!(quiet_peak < 1.0e-5f && !gate.is_open())) {
            std::cerr << "FAIL: NoiseGate did not suppress quiet hiss (peak=" << quiet_peak << ")\n";
            return 1;
        }
    }

    // 15. v1.4 Chromatic Guitar Tuner (YIN): E2 (82.41 Hz), A2 (110 Hz), A4 (440 Hz)
    {
        struct NoteCase { double hz; const char* name; };
        const NoteCase cases[] = {
            {82.4069, "E2"},
            {110.0, "A2"},
            {440.0, "A4"},
        };
        for (const auto& tc : cases) {
            Engine t_eng;
            t_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 512});
            t_eng.set_signal_source(SignalSource::LiveGuitar);
            t_eng.set_bypass_monitoring(true);

            std::vector<float> sine(4096);
            std::vector<float> dummy_out(4096);
            for (std::size_t i = 0; i < sine.size(); ++i) {
                sine[i] = 0.25f * std::sin(2.0f * 3.14159265f * static_cast<float>(tc.hz) * static_cast<float>(i) / 48000.0f);
            }
            t_eng.process_duplex(sine.data(), 1, dummy_out.data(), 1, 4096);
            const auto rd = t_eng.tuner().analyze(48000.0);
            if (!rd.valid || std::string(rd.note_name.data()) != tc.name || std::fabs(rd.cents) > 3.5f) {
                std::cerr << "FAIL: Tuner mismatch for " << tc.name << " (" << tc.hz
                          << " Hz): got valid=" << rd.valid << " note=" << rd.note_name.data()
                          << " freq=" << rd.frequency_hz << " cents=" << rd.cents << "\n";
                return 1;
            }
        }
    }

    // 16. v1.4 Lock-Free WAV Recorder + 24-bit Stereo WAV File Export
    {
        Engine rec_eng;
        rec_eng.prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        rec_eng.set_signal_source(SignalSource::LiveGuitar);
        rec_eng.set_bypass_monitoring(true);

        rec_eng.wav_recorder().start_recording(48000.0);
        std::vector<float> in_blk(256, 0.2f);
        std::vector<float> out_blk(256, 0.0f);
        for (int b = 0; b < 4; ++b) {
            rec_eng.process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
            rec_eng.wav_recorder().drain_to_storage();
        }
        rec_eng.wav_recorder().stop_recording();

        if (rec_eng.wav_recorder().recorded_frames() != 1024 ||
            rec_eng.wav_recorder().dropped_samples() != 0) {
            std::cerr << "FAIL: WavRecorder frame count mismatch: "
                      << rec_eng.wav_recorder().recorded_frames() << "\n";
            return 1;
        }

        const auto tmp_wav = std::filesystem::temp_directory_path() / "tonegrid_v14_rec_test.wav";
        std::string werr;
        if (!rec_eng.wav_recorder().save_wav_24bit(tmp_wav, werr, true)) {
            std::cerr << "FAIL: save_wav_24bit failed: " << werr << "\n";
            return 1;
        }
        std::ifstream ifs(tmp_wav, std::ios::binary);
        char hdr[12] = {};
        ifs.read(hdr, 12);
        ifs.close();
        const auto fsz = std::filesystem::file_size(tmp_wav);
        std::error_code ec;
        std::filesystem::remove(tmp_wav, ec);

        if (std::string(hdr, 4) != "RIFF" || std::string(hdr + 8, 4) != "WAVE" || fsz != 44 + 1024 * 6) {
            std::cerr << "FAIL: Exported 24-bit WAV header or file size invalid (size=" << fsz << ")\n";
            return 1;
        }
    }

    // 17. v1.4 Built-in Royalty-Free Cabinet IR Library (all 4 presets)
    {
        for (const auto& info : builtin_ir_presets()) {
            auto ir_samples = generate_builtin_ir_samples(info.preset, 48000);
            IrConvolver conv;
            conv.prepare(48000.0);
            std::string err;
            if (!conv.load_impulse(std::move(ir_samples), 48000, err)) {
                std::cerr << "FAIL: Built-in IR load failed for " << info.name << ": " << err << "\n";
                return 1;
            }
            conv.prepare(48000.0);
            std::array<float, 256> blk{};
            blk[0] = 0.8f;
            conv.process_mono_in_place(blk.data(), 256, 48000.0);
            float peak = 0.0f;
            for (float s : blk) {
                if (!std::isfinite(s)) {
                    std::cerr << "FAIL: Built-in IR produced NaN for " << info.name << "\n";
                    return 1;
                }
                peak = std::max(peak, std::fabs(s));
            }
            if (peak < 1.0e-3f) {
                std::cerr << "FAIL: Built-in IR output silent for " << info.name << "\n";
                return 1;
            }
        }
    }

    // 18. v2.0 High Sample-Rate Chromatic Tuner (96 kHz Bass E1 41.2 Hz & Guitar E2 82.4 Hz)
    {
        struct HiRateCase { double hz; double sr; const char* name; };
        const HiRateCase cases[] = {
            {41.2034, 96000.0, "E1"},
            {82.4069, 96000.0, "E2"},
        };
        for (const auto& tc : cases) {
            auto t_eng = std::make_unique<Engine>();
            t_eng->prepare(EngineConfig{.sample_rate = tc.sr, .max_block_size = 512});
            t_eng->set_signal_source(SignalSource::LiveGuitar);
            t_eng->set_bypass_monitoring(true);
            std::vector<float> in_blk(512, 0.0f);
            std::vector<float> out_blk(512, 0.0f);
            for (int b = 0; b < 18; ++b) {
                for (int i = 0; i < 512; ++i) {
                    in_blk[static_cast<std::size_t>(i)] =
                        0.4f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * tc.hz *
                                                           static_cast<double>(b * 512 + i) / tc.sr));
                }
                t_eng->process_duplex(in_blk.data(), 1, out_blk.data(), 1, 512);
            }
            const auto rd = t_eng->tuner().analyze(tc.sr);
            if (!rd.valid || std::string(rd.note_name.data()) != tc.name || std::fabs(rd.cents) > 5.0f) {
                std::cerr << "FAIL: 96kHz Tuner failed on " << tc.name
                          << " (got valid=" << rd.valid << " note=" << rd.note_name.data()
                          << " hz=" << rd.frequency_hz << " cents=" << rd.cents << ")\n";
                return 1;
            }
        }
    }

    // 19. v2.0 Pre-Chain Dry DI Mini-Looper + Continuity Multimeter Beep
    {
        auto l_eng = std::make_unique<Engine>();
        l_eng->prepare(EngineConfig{.sample_rate = 48000.0, .max_block_size = 256});
        l_eng->set_signal_source(SignalSource::LiveGuitar);
        l_eng->set_bypass_monitoring(true);

        std::vector<float> in_blk(256, 0.0f);
        std::vector<float> out_blk(256, 0.0f);
        l_eng->di_looper().start_recording();
        for (int b = 0; b < 4; ++b) {
            for (int i = 0; i < 256; ++i) {
                in_blk[static_cast<std::size_t>(i)] = 0.35f * std::sin(2.0f * 3.14159265f * 440.0f *
                                                                        static_cast<float>(b * 256 + i) / 48000.0f);
            }
            l_eng->process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
        }
        l_eng->di_looper().stop_recording_and_play();
        if (l_eng->di_looper().state() != LooperState::Playing || l_eng->di_looper().loop_frames() != 1024U) {
            std::cerr << "FAIL: DiLooper failed to transition to Playing\n";
            return 1;
        }
        // Now feed silence into live input — looper must still output looped dry DI!
        std::fill(in_blk.begin(), in_blk.end(), 0.0f);
        l_eng->process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
        float loop_peak = 0.0f;
        for (float s : out_blk) loop_peak = std::max(loop_peak, std::fabs(s));
        if (loop_peak < 0.2f) {
            std::cerr << "FAIL: DiLooper output silent during loop playback (peak=" << loop_peak << ")\n";
            return 1;
        }

        // Trigger continuity beep on silent input and verify audible beep pulse
        l_eng->di_looper().clear();
        l_eng->trigger_continuity_beep();
        l_eng->process_duplex(in_blk.data(), 1, out_blk.data(), 1, 256);
        float beep_peak = 0.0f;
        for (float s : out_blk) beep_peak = std::max(beep_peak, std::fabs(s));
        if (beep_peak < 0.05f) {
            std::cerr << "FAIL: Continuity beep was silent (peak=" << beep_peak << ")\n";
            return 1;
        }
    }

    // 20. v2.0 SPICE Analyzer (Bode + Transfer + Harmonics), Tolerances, Mod Diff & AI Tone Matcher
    {
        const char* clip_json = R"({
            "name": "Simple Diode Clipper",
            "supply_voltage": 9.0,
            "input_node": "in",
            "output_node": "out",
            "components": [
                {"id": "R1", "type": "R", "value": "10k", "pins": {"a": "in", "b": "out"}},
                {"id": "C1", "type": "C", "value": "10n", "pins": {"a": "out", "b": "0"}},
                {"id": "D1", "type": "Diode", "model": "1N4148", "pins": {"anode": "out", "cathode": "0"}},
                {"id": "D2", "type": "Diode", "model": "1N4148", "pins": {"anode": "0", "cathode": "out"}}
            ]
        })";
        spice::CircuitNetlist net;
        std::string err;
        if (!spice::parse_netlist_json(clip_json, net, err)) {
            std::cerr << "FAIL: parse_netlist_json failed: " << err << "\n";
            return 1;
        }
        const auto analysis = spice::analyze_circuit(net, {}, 48000.0, 9.0, 0.0);
        if (!analysis.valid || analysis.bode.size() < 20 || analysis.transfer.size() < 32) {
            std::cerr << "FAIL: analyze_circuit failed: " << analysis.error << "\n";
            return 1;
        }
        // Verify Dying Battery (5.8V + 120 Ohm sag) keeps DC settled & finite
        const auto sag_analysis = spice::analyze_circuit(net, {}, 48000.0, 5.8, 120.0);
        if (!sag_analysis.valid || !std::isfinite(sag_analysis.bode.front().mag_db)) {
            std::cerr << "FAIL: analyze_circuit with Dying Battery 5.8V failed\n";
            return 1;
        }
        if (DiLooper::max_seconds(96000.0) < 15.9) {
            std::cerr << "FAIL: DiLooper::max_seconds(96kHz) should support full 16s\n";
            return 1;
        }
        const auto tol_net = spice::apply_component_tolerances(net, spice::ToleranceConfig{5.0, 10.0, 20.0}, 42U);
        const auto diffs = spice::diff_netlists(net, tol_net);
        if (diffs.empty()) {
            std::cerr << "FAIL: apply_component_tolerances produced no differences\n";
            return 1;
        }
        // Run Tone Matcher on 1 mutable part (C1) against synthetic bright target
        std::vector<float> dry(2048, 0.0f);
        std::vector<float> ref(2048, 0.0f);
        for (std::size_t i = 0; i < dry.size(); ++i) {
            const double t = static_cast<double>(i) / 48000.0;
            dry[i] = static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 440.0 * t) +
                                        0.2 * std::sin(2.0 * 3.14159265 * 2200.0 * t));
            ref[i] = std::tanh(dry[i] * 2.0f) * 0.5f;
        }
        spice::ToneMatchConfig tcfg{};
        tcfg.mutable_component_ids = {"C1", "D1"};
        tcfg.max_rounds = 1;
        tcfg.sample_rate = 48000.0;
        const auto mres = spice::run_tone_matcher(net, dry, ref, tcfg);
        if (!mres.success || mres.evaluations < 2) {
            std::cerr << "FAIL: run_tone_matcher failed: " << mres.error << "\n";
            return 1;
        }
    }

    std::cout << "core_dsp_tests PASSED\n";
    return 0;
}
