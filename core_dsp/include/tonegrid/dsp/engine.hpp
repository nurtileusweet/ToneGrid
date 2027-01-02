#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>

#include "tonegrid/dsp/di_looper.hpp"
#include "tonegrid/dsp/di_player.hpp"
#include "tonegrid/dsp/ir_convolver.hpp"
#include "tonegrid/dsp/meter.hpp"
#include "tonegrid/dsp/nam_processor.hpp"
#include "tonegrid/dsp/noise_gate.hpp"
#include "tonegrid/dsp/spectrum_analyzer.hpp"
#include "tonegrid/dsp/spice/spice_processor.hpp"
#include "tonegrid/dsp/tuner.hpp"
#include "tonegrid/dsp/wav_recorder.hpp"

namespace tonegrid::dsp {

struct EngineConfig {
    double sample_rate = 48000.0;
    std::uint32_t max_block_size = 512;
};

enum class InputChannelMode : std::uint8_t {
    Channel1 = 0,
    Channel2 = 1,
    StereoMix = 2,
};

enum class SignalSource : std::uint8_t {
    LiveGuitar = 0,
    DiFile = 1,
};

enum class AbMonitorMode : std::uint8_t {
    YourCircuit = 0,
    ReferencePedal = 1,
};

class Engine {
public:
    static_assert(std::atomic<bool>::is_always_lock_free, "Engine requires lock-free atomic<bool>");
    static_assert(std::atomic<float>::is_always_lock_free, "Engine requires lock-free atomic<float>");
    static_assert(std::atomic<std::uint8_t>::is_always_lock_free, "Engine requires lock-free atomic<uint8_t>");

    static constexpr float kMinGainDb = -24.0f;
    static constexpr float kMaxGainDb = 24.0f;
    static constexpr std::size_t kMaxSpiceSlots = 4;

    Engine() = default;

    void prepare(const EngineConfig& config);
    [[nodiscard]] const EngineConfig& config() const noexcept;

    void set_bypass_monitoring(bool enabled) noexcept;
    [[nodiscard]] bool bypass_monitoring() const noexcept;

    void set_input_channel_mode(InputChannelMode mode) noexcept;
    [[nodiscard]] InputChannelMode input_channel_mode() const noexcept;

    void set_signal_source(SignalSource source) noexcept;
    [[nodiscard]] SignalSource signal_source() const noexcept;

    // Synchronized A/B switch: Your Circuit <-> Reference Pedal recording (lock-free).
    void set_ab_mode(AbMonitorMode mode) noexcept;
    [[nodiscard]] AbMonitorMode ab_mode() const noexcept;

    // Automatic loudness matching (+/-12 dB) for fair A/B tone comparisons (lock-free).
    void set_ab_auto_level(bool enabled) noexcept;
    [[nodiscard]] bool ab_auto_level() const noexcept;

    // Lock-free gain controls (dB, smoothly ramped per-sample inside process_duplex).
    void set_input_gain_db(float gain_db) noexcept;
    [[nodiscard]] float input_gain_db() const noexcept;

    void set_output_gain_db(float gain_db) noexcept;
    [[nodiscard]] float output_gain_db() const noexcept;

    // Lock-free per-stage bypass switches (smoothly crossfaded inside process_duplex).
    void set_spice_bypass(bool bypassed) noexcept;
    [[nodiscard]] bool spice_bypass() const noexcept;

    void set_spice_slot_bypass(std::size_t slot_index, bool bypassed) noexcept;
    [[nodiscard]] bool spice_slot_bypass(std::size_t slot_index) const noexcept;

    void set_nam_bypass(bool bypassed) noexcept;
    [[nodiscard]] bool nam_bypass() const noexcept;

    void set_ir_bypass(bool bypassed) noexcept;
    [[nodiscard]] bool ir_bypass() const noexcept;

    [[nodiscard]] DiPlayer& di_player() noexcept;
    [[nodiscard]] const DiPlayer& di_player() const noexcept;

    // Convenience alias for Slot 0 (primary SPICE pedalboard slot).
    [[nodiscard]] spice::SpiceProcessor& spice_processor() noexcept;
    [[nodiscard]] const spice::SpiceProcessor& spice_processor() const noexcept;

    // Multi-pedal serial SPICE chain (Slot 0 -> Slot 1 -> Slot 2 -> Slot 3 -> NAM -> IR -> Noise Gate).
    [[nodiscard]] spice::SpiceProcessor& spice_slot(std::size_t slot_index) noexcept;
    [[nodiscard]] const spice::SpiceProcessor& spice_slot(std::size_t slot_index) const noexcept;

    [[nodiscard]] NamProcessor& nam_processor() noexcept;
    [[nodiscard]] const NamProcessor& nam_processor() const noexcept;

    [[nodiscard]] IrConvolver& ir_convolver() noexcept;
    [[nodiscard]] const IrConvolver& ir_convolver() const noexcept;

    [[nodiscard]] NoiseGate& noise_gate() noexcept;
    [[nodiscard]] const NoiseGate& noise_gate() const noexcept;

    [[nodiscard]] SpectrumAnalyzer& spectrum_analyzer() noexcept;
    [[nodiscard]] const SpectrumAnalyzer& spectrum_analyzer() const noexcept;

    [[nodiscard]] ChromaticTuner& tuner() noexcept;
    [[nodiscard]] const ChromaticTuner& tuner() const noexcept;

    [[nodiscard]] WavRecorder& wav_recorder() noexcept;
    [[nodiscard]] const WavRecorder& wav_recorder() const noexcept;

    [[nodiscard]] DiLooper& di_looper() noexcept;
    [[nodiscard]] const DiLooper& di_looper() const noexcept;

    // Triggers a short synthesized multimeter continuity beep (~2.4 kHz, 75 ms, lock-free).
    void trigger_continuity_beep() noexcept;

    // Real-time audio callback entry point: strictly lock-free and allocation-free.
    void process_duplex(
        const float* input,
        std::uint32_t input_channels,
        float* output,
        std::uint32_t output_channels,
        std::uint32_t frame_count) noexcept;

    [[nodiscard]] MeterSnapshot input_meter() const noexcept;
    [[nodiscard]] MeterSnapshot output_meter() const noexcept;
    void clear_clip_indicators() noexcept;

    [[nodiscard]] static constexpr std::string_view module_name() noexcept {
        return "core_dsp";
    }

private:
    static constexpr std::uint32_t kWorkChunkFrames = NamProcessor::kMaxChunkFrames;

    EngineConfig config_{};
    std::atomic<bool> bypass_monitoring_{true};
    std::atomic<std::uint8_t> input_channel_mode_{static_cast<std::uint8_t>(InputChannelMode::Channel1)};
    std::atomic<std::uint8_t> signal_source_{static_cast<std::uint8_t>(SignalSource::LiveGuitar)};
    std::atomic<std::uint8_t> ab_mode_{static_cast<std::uint8_t>(AbMonitorMode::YourCircuit)};
    std::atomic<bool> ab_auto_level_{true};

    std::atomic<float> input_gain_db_{0.0f};
    std::atomic<float> output_gain_db_{0.0f};
    std::atomic<bool> spice_bypass_{false};
    std::array<std::atomic<bool>, kMaxSpiceSlots> spice_slot_bypass_{};
    std::atomic<bool> nam_bypass_{false};
    std::atomic<bool> ir_bypass_{false};

    DiPlayer di_player_{};
    std::array<spice::SpiceProcessor, kMaxSpiceSlots> spice_slots_{};
    NamProcessor nam_processor_{};
    IrConvolver ir_convolver_{};
    NoiseGate noise_gate_{};
    SpectrumAnalyzer spectrum_analyzer_{};
    ChromaticTuner tuner_{};
    WavRecorder wav_recorder_{};
    DiLooper di_looper_{};
    std::atomic<std::uint32_t> continuity_beep_samples_{0};
    double continuity_beep_phase_ = 0.0;
    LevelMeter input_meter_{};
    LevelMeter output_meter_{};

    // Audio-thread-only fixed scratch buffers and smoothing states (zero heap allocation).
    std::array<float, kWorkChunkFrames> mono_work_buffer_{};
    std::array<float, kWorkChunkFrames> dry_scratch_buffer_{};
    std::array<float, kWorkChunkFrames> slot_dry_buffer_{};
    std::array<float, kWorkChunkFrames> reference_buffer_{};
    std::array<float, kWorkChunkFrames> circuit_fft_buffer_{};
    std::array<float, kWorkChunkFrames> recorder_scratch_buffer_{};
    float source_blend_ = 0.0f;
    float ab_ref_blend_ = 0.0f;
    float ab_circuit_env_ = 0.0f;
    float ab_ref_env_ = 0.0f;
    float ab_ref_comp_gain_ = 1.0f;
    float smoothed_input_gain_ = 1.0f;
    float smoothed_output_gain_ = 1.0f;
    float spice_wet_blend_ = 1.0f;
    std::array<float, kMaxSpiceSlots> spice_slot_wet_blend_{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, kMaxSpiceSlots> spice_slot_pad_gain_{1.0f, 1.0f, 1.0f, 1.0f};
    float nam_wet_blend_ = 1.0f;
    float ir_wet_blend_ = 1.0f;
};

} // namespace tonegrid::dsp
