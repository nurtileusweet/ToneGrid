#include "tonegrid/dsp/engine.hpp"

#include <algorithm>
#include <cmath>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#define TONEGRID_HAS_SSE_CSR 1
#elif defined(__x86_64__) || defined(__SSE2__)
#include <xmmintrin.h>
#define TONEGRID_HAS_SSE_CSR 1
#endif

namespace tonegrid::dsp {

namespace {

// RAII guard enabling Flush-To-Zero (FTZ) and Denormals-Are-Zero (DAZ) on the audio callback thread
// so IIR filters, oversamplers, NAM neural layers, and FFT tails never trigger x86 subnormal CPU spikes.
struct ScopedDenormalDisabler {
#if defined(TONEGRID_HAS_SSE_CSR)
    unsigned int prev_csr = 0;
    ScopedDenormalDisabler() noexcept : prev_csr(_mm_getcsr()) {
        _mm_setcsr(prev_csr | 0x8040U);
    }
    ~ScopedDenormalDisabler() noexcept {
        _mm_setcsr(prev_csr);
    }
#else
    ScopedDenormalDisabler() noexcept = default;
#endif
};

[[nodiscard]] inline float db_to_linear(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

[[nodiscard]] inline float sanitize_sample(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    if (std::fabs(x) < 1.0e-20f) {
        return 0.0f;
    }
    return x;
}

[[nodiscard]] inline float extract_live_sample(
    const float* input,
    std::uint32_t input_channels,
    std::uint32_t frame_index,
    InputChannelMode channel_mode) noexcept {
    if (input == nullptr || input_channels == 0) {
        return 0.0f;
    }

    const float* frame_in = input + static_cast<std::size_t>(frame_index) * input_channels;
    float sample = 0.0f;
    switch (channel_mode) {
    case InputChannelMode::Channel1:
        sample = frame_in[0];
        break;
    case InputChannelMode::Channel2:
        sample = (input_channels > 1) ? frame_in[1] : frame_in[0];
        break;
    case InputChannelMode::StereoMix:
        if (input_channels == 1) {
            sample = frame_in[0];
        } else {
            float sum = 0.0f;
            for (std::uint32_t ch = 0; ch < input_channels; ++ch) {
                sum += frame_in[ch];
            }
            sample = sum / static_cast<float>(input_channels);
        }
        break;
    }
    return sanitize_sample(sample);
}

} // namespace

void Engine::prepare(const EngineConfig& config) {
    config_ = config;
    if (config_.sample_rate <= 0.0) {
        config_.sample_rate = 48000.0;
    }
    source_blend_ = (signal_source() == SignalSource::DiFile) ? 1.0f : 0.0f;
    ab_ref_blend_ = (ab_mode() == AbMonitorMode::ReferencePedal) ? 1.0f : 0.0f;
    smoothed_input_gain_ = db_to_linear(input_gain_db());
    smoothed_output_gain_ = db_to_linear(output_gain_db());
    spice_wet_blend_ = spice_bypass() ? 0.0f : 1.0f;
    for (std::size_t s = 0; s < kMaxSpiceSlots; ++s) {
        spice_slot_wet_blend_[s] = spice_slot_bypass(s) ? 0.0f : 1.0f;
        spice_slots_[s].prepare(config_.sample_rate);
    }
    constexpr float kInitInterStagePad = 0.39810717f; // -8 dB
    for (std::size_t s = 0; s < kMaxSpiceSlots; ++s) {
        const bool self_active = !spice_slot_bypass(s) && spice_slots_[s].is_loaded_rt();
        bool downstream_active = false;
        for (std::size_t k = s + 1; k < kMaxSpiceSlots; ++k) {
            if (!spice_slot_bypass(k) && spice_slots_[k].is_loaded_rt()) {
                downstream_active = true;
                break;
            }
        }
        spice_slot_pad_gain_[s] = (self_active && downstream_active) ? kInitInterStagePad : 1.0f;
    }
    nam_wet_blend_ = nam_bypass() ? 0.0f : 1.0f;
    ir_wet_blend_ = ir_bypass() ? 0.0f : 1.0f;

    nam_processor_.prepare(config_.sample_rate, config_.max_block_size);
    ir_convolver_.prepare(config_.sample_rate);
    noise_gate_.prepare(config_.sample_rate);
    spectrum_analyzer_.reset();
    tuner_.reset();
    ab_circuit_env_ = 0.0f;
    ab_ref_env_ = 0.0f;
    ab_ref_comp_gain_ = 1.0f;
    input_meter_.prepare(config_.sample_rate);
    output_meter_.prepare(config_.sample_rate);
}

const EngineConfig& Engine::config() const noexcept {
    return config_;
}

void Engine::set_bypass_monitoring(bool enabled) noexcept {
    bypass_monitoring_.store(enabled, std::memory_order_relaxed);
}

bool Engine::bypass_monitoring() const noexcept {
    return bypass_monitoring_.load(std::memory_order_relaxed);
}

void Engine::set_input_channel_mode(InputChannelMode mode) noexcept {
    input_channel_mode_.store(static_cast<std::uint8_t>(mode), std::memory_order_relaxed);
}

InputChannelMode Engine::input_channel_mode() const noexcept {
    return static_cast<InputChannelMode>(input_channel_mode_.load(std::memory_order_relaxed));
}

void Engine::set_signal_source(SignalSource source) noexcept {
    signal_source_.store(static_cast<std::uint8_t>(source), std::memory_order_relaxed);
}

SignalSource Engine::signal_source() const noexcept {
    return static_cast<SignalSource>(signal_source_.load(std::memory_order_relaxed));
}

void Engine::set_ab_mode(AbMonitorMode mode) noexcept {
    ab_mode_.store(static_cast<std::uint8_t>(mode), std::memory_order_relaxed);
}

AbMonitorMode Engine::ab_mode() const noexcept {
    return static_cast<AbMonitorMode>(ab_mode_.load(std::memory_order_relaxed));
}

void Engine::set_ab_auto_level(bool enabled) noexcept {
    ab_auto_level_.store(enabled, std::memory_order_relaxed);
}

bool Engine::ab_auto_level() const noexcept {
    return ab_auto_level_.load(std::memory_order_relaxed);
}

void Engine::set_input_gain_db(float gain_db) noexcept {
    input_gain_db_.store(std::clamp(gain_db, kMinGainDb, kMaxGainDb), std::memory_order_relaxed);
}

float Engine::input_gain_db() const noexcept {
    return input_gain_db_.load(std::memory_order_relaxed);
}

void Engine::set_output_gain_db(float gain_db) noexcept {
    output_gain_db_.store(std::clamp(gain_db, kMinGainDb, kMaxGainDb), std::memory_order_relaxed);
}

float Engine::output_gain_db() const noexcept {
    return output_gain_db_.load(std::memory_order_relaxed);
}

void Engine::set_spice_bypass(bool bypassed) noexcept {
    spice_bypass_.store(bypassed, std::memory_order_relaxed);
}

bool Engine::spice_bypass() const noexcept {
    return spice_bypass_.load(std::memory_order_relaxed);
}

void Engine::set_spice_slot_bypass(std::size_t slot_index, bool bypassed) noexcept {
    if (slot_index < kMaxSpiceSlots) {
        spice_slot_bypass_[slot_index].store(bypassed, std::memory_order_relaxed);
    }
}

bool Engine::spice_slot_bypass(std::size_t slot_index) const noexcept {
    return (slot_index < kMaxSpiceSlots)
               ? spice_slot_bypass_[slot_index].load(std::memory_order_relaxed)
               : true;
}

void Engine::set_nam_bypass(bool bypassed) noexcept {
    nam_bypass_.store(bypassed, std::memory_order_relaxed);
}

bool Engine::nam_bypass() const noexcept {
    return nam_bypass_.load(std::memory_order_relaxed);
}

void Engine::set_ir_bypass(bool bypassed) noexcept {
    ir_bypass_.store(bypassed, std::memory_order_relaxed);
}

bool Engine::ir_bypass() const noexcept {
    return ir_bypass_.load(std::memory_order_relaxed);
}

DiPlayer& Engine::di_player() noexcept {
    return di_player_;
}

const DiPlayer& Engine::di_player() const noexcept {
    return di_player_;
}

spice::SpiceProcessor& Engine::spice_processor() noexcept {
    return spice_slots_[0];
}

const spice::SpiceProcessor& Engine::spice_processor() const noexcept {
    return spice_slots_[0];
}

spice::SpiceProcessor& Engine::spice_slot(std::size_t slot_index) noexcept {
    return spice_slots_[std::min(slot_index, kMaxSpiceSlots - 1)];
}

const spice::SpiceProcessor& Engine::spice_slot(std::size_t slot_index) const noexcept {
    return spice_slots_[std::min(slot_index, kMaxSpiceSlots - 1)];
}

NamProcessor& Engine::nam_processor() noexcept {
    return nam_processor_;
}

const NamProcessor& Engine::nam_processor() const noexcept {
    return nam_processor_;
}

IrConvolver& Engine::ir_convolver() noexcept {
    return ir_convolver_;
}

const IrConvolver& Engine::ir_convolver() const noexcept {
    return ir_convolver_;
}

NoiseGate& Engine::noise_gate() noexcept {
    return noise_gate_;
}

const NoiseGate& Engine::noise_gate() const noexcept {
    return noise_gate_;
}

SpectrumAnalyzer& Engine::spectrum_analyzer() noexcept {
    return spectrum_analyzer_;
}

const SpectrumAnalyzer& Engine::spectrum_analyzer() const noexcept {
    return spectrum_analyzer_;
}

ChromaticTuner& Engine::tuner() noexcept {
    return tuner_;
}

const ChromaticTuner& Engine::tuner() const noexcept {
    return tuner_;
}

WavRecorder& Engine::wav_recorder() noexcept {
    return wav_recorder_;
}

const WavRecorder& Engine::wav_recorder() const noexcept {
    return wav_recorder_;
}

DiLooper& Engine::di_looper() noexcept {
    return di_looper_;
}

const DiLooper& Engine::di_looper() const noexcept {
    return di_looper_;
}

void Engine::trigger_continuity_beep() noexcept {
    const double sr = (config_.sample_rate > 0.0) ? config_.sample_rate : 48000.0;
    continuity_beep_samples_.store(static_cast<std::uint32_t>(sr * 0.075), std::memory_order_release);
}

void Engine::process_duplex(
    const float* input,
    std::uint32_t input_channels,
    float* output,
    std::uint32_t output_channels,
    std::uint32_t frame_count) noexcept {
    if (frame_count == 0) {
        return;
    }

    const ScopedDenormalDisabler denormal_guard{};

    const bool monitor_enabled = bypass_monitoring_.load(std::memory_order_relaxed);
    const auto channel_mode = static_cast<InputChannelMode>(
        input_channel_mode_.load(std::memory_order_relaxed));
    const auto target_source = static_cast<SignalSource>(
        signal_source_.load(std::memory_order_relaxed));
    const auto target_ab = static_cast<AbMonitorMode>(
        ab_mode_.load(std::memory_order_relaxed));

    const float target_in_gain = db_to_linear(input_gain_db_.load(std::memory_order_relaxed));
    const float target_out_gain = db_to_linear(output_gain_db_.load(std::memory_order_relaxed));
    const float target_spice_wet = spice_bypass_.load(std::memory_order_relaxed) ? 0.0f : 1.0f;
    const float target_nam_wet = nam_bypass_.load(std::memory_order_relaxed) ? 0.0f : 1.0f;
    const float target_ir_wet = ir_bypass_.load(std::memory_order_relaxed) ? 0.0f : 1.0f;

    const double sr = (config_.sample_rate > 0.0) ? config_.sample_rate : 48000.0;
    const float target_blend = (target_source == SignalSource::DiFile) ? 1.0f : 0.0f;
    const float target_ab_ref = (target_ab == AbMonitorMode::ReferencePedal) ? 1.0f : 0.0f;
    const float source_blend_step = 1.0f / std::max(1.0f, static_cast<float>(sr * 0.0025));
    const float bypass_blend_step = 1.0f / std::max(1.0f, static_cast<float>(sr * 0.005));
    const float gain_smooth_coeff = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.004)));

    di_player_.begin_block();

    float in_peak = 0.0f;
    double in_sum_sq = 0.0;
    float out_peak = 0.0f;
    double out_sum_sq = 0.0;

    std::uint32_t offset = 0;
    while (offset < frame_count) {
        const std::uint32_t chunk = std::min(frame_count - offset, kWorkChunkFrames);

        // 1. Source stage (Live Guitar / DI File) + smoothed Input Gain + input metering
        for (std::uint32_t i = 0; i < chunk; ++i) {
            if (source_blend_ < target_blend) {
                source_blend_ = std::min(target_blend, source_blend_ + source_blend_step);
            } else if (source_blend_ > target_blend) {
                source_blend_ = std::max(target_blend, source_blend_ - source_blend_step);
            }

            const float live_sample =
                (source_blend_ < 1.0f)
                    ? extract_live_sample(input, input_channels, offset + i, channel_mode)
                    : 0.0f;
            float ref_sample = 0.0f;
            const float di_sample =
                (source_blend_ > 0.0f)
                    ? sanitize_sample(di_player_.next_sample(sr, &ref_sample))
                    : 0.0f;
            reference_buffer_[i] = sanitize_sample(ref_sample);

            smoothed_input_gain_ += (target_in_gain - smoothed_input_gain_) * gain_smooth_coeff;
            const float mono_in =
                (live_sample * (1.0f - source_blend_) + di_sample * source_blend_) *
                smoothed_input_gain_;
            mono_work_buffer_[i] = mono_in;

            const float abs_in = std::fabs(mono_in);
            in_peak = std::max(in_peak, abs_in);
            in_sum_sq += static_cast<double>(mono_in) * static_cast<double>(mono_in);
        }

        // Feed lock-free chromatic tuner directly from clean input stage
        tuner_.push_samples(mono_work_buffer_.data(), chunk);

        // Pre-chain Dry DI Mini-Looper (records dry guitar or loops it into the SPICE chain)
        di_looper_.process_rt(mono_work_buffer_.data(), chunk, sr);

        // 2. Real-Time SPICE Pedalboard Chain (Slot 0 -> Slot 1 -> Slot 2 -> Slot 3, BEFORE NAM)
        const bool spice_fully_bypassed = (spice_wet_blend_ <= 0.0f && target_spice_wet <= 0.0f);
        if (spice_fully_bypassed) {
            for (std::size_t s = 0; s < kMaxSpiceSlots; ++s) {
                spice_slots_[s].advance_epoch_bypassed(mono_work_buffer_[chunk - 1]);
            }
        } else {
            const bool need_master_crossfade = (spice_wet_blend_ < 1.0f || target_spice_wet < 1.0f);
            if (need_master_crossfade) {
                std::copy_n(mono_work_buffer_.data(), chunk, dry_scratch_buffer_.data());
            }

            constexpr float kInterStagePad = 0.39810717f; // -8 dB between cascaded SPICE pedals

            // Pre-fetch per-slot active target state so inter-stage padding stays consistent
            // and smoothly ramped even while any slot is mid-crossfade.
            std::array<float, kMaxSpiceSlots> slot_target_wet{};
            std::array<bool, kMaxSpiceSlots> slot_loaded{};
            for (std::size_t s = 0; s < kMaxSpiceSlots; ++s) {
                slot_loaded[s] = spice_slots_[s].is_loaded_rt();
                slot_target_wet[s] =
                    (slot_loaded[s] && !spice_slot_bypass_[s].load(std::memory_order_relaxed))
                        ? 1.0f
                        : 0.0f;
            }

            for (std::size_t s = 0; s < kMaxSpiceSlots; ++s) {
                const float target_slot_wet = slot_target_wet[s];
                const bool slot_bypassed = (spice_slot_wet_blend_[s] <= 0.0f && target_slot_wet <= 0.0f);
                if (slot_bypassed || !slot_loaded[s]) {
                    spice_slots_[s].advance_epoch_bypassed(mono_work_buffer_[chunk - 1]);
                    spice_slot_wet_blend_[s] = 0.0f;
                    spice_slot_pad_gain_[s] = 1.0f;
                } else {
                    const bool need_slot_xfade =
                        (spice_slot_wet_blend_[s] < 1.0f || target_slot_wet < 1.0f);
                    if (need_slot_xfade) {
                        std::copy_n(mono_work_buffer_.data(), chunk, slot_dry_buffer_.data());
                    }
                    spice_slots_[s].process_mono_in_place(mono_work_buffer_.data(), chunk, sr);
                    if (need_slot_xfade) {
                        for (std::uint32_t i = 0; i < chunk; ++i) {
                            if (spice_slot_wet_blend_[s] < target_slot_wet) {
                                spice_slot_wet_blend_[s] =
                                    std::min(target_slot_wet, spice_slot_wet_blend_[s] + bypass_blend_step);
                            } else if (spice_slot_wet_blend_[s] > target_slot_wet) {
                                spice_slot_wet_blend_[s] =
                                    std::max(target_slot_wet, spice_slot_wet_blend_[s] - bypass_blend_step);
                            }
                            const float w = spice_slot_wet_blend_[s];
                            mono_work_buffer_[i] =
                                slot_dry_buffer_[i] * (1.0f - w) + mono_work_buffer_[i] * w;
                        }
                    }

                    // Determine if any downstream pedal (k > s) is active so we pad (-8 dB) smoothly.
                    bool has_downstream = false;
                    for (std::size_t k = s + 1; k < kMaxSpiceSlots; ++k) {
                        if (slot_target_wet[k] > 0.0f) {
                            has_downstream = true;
                            break;
                        }
                    }
                    const float target_pad =
                        (target_slot_wet > 0.0f && has_downstream) ? kInterStagePad : 1.0f;
                    if (spice_slot_pad_gain_[s] != 1.0f || target_pad != 1.0f) {
                        const float pad_step = bypass_blend_step * (1.0f - kInterStagePad);
                        for (std::uint32_t i = 0; i < chunk; ++i) {
                            if (spice_slot_pad_gain_[s] < target_pad) {
                                spice_slot_pad_gain_[s] =
                                    std::min(target_pad, spice_slot_pad_gain_[s] + pad_step);
                            } else if (spice_slot_pad_gain_[s] > target_pad) {
                                spice_slot_pad_gain_[s] =
                                    std::max(target_pad, spice_slot_pad_gain_[s] - pad_step);
                            }
                            mono_work_buffer_[i] *= spice_slot_pad_gain_[s];
                        }
                    }
                }
            }

            if (need_master_crossfade) {
                for (std::uint32_t i = 0; i < chunk; ++i) {
                    if (spice_wet_blend_ < target_spice_wet) {
                        spice_wet_blend_ = std::min(target_spice_wet, spice_wet_blend_ + bypass_blend_step);
                    } else if (spice_wet_blend_ > target_spice_wet) {
                        spice_wet_blend_ = std::max(target_spice_wet, spice_wet_blend_ - bypass_blend_step);
                    }
                    mono_work_buffer_[i] =
                        dry_scratch_buffer_[i] * (1.0f - spice_wet_blend_) +
                        mono_work_buffer_[i] * spice_wet_blend_;
                }
            }
        }

        // 3. Neural Amp Modeler stage with click-free Bypass crossfade
        const bool nam_fully_bypassed = (nam_wet_blend_ <= 0.0f && target_nam_wet <= 0.0f);
        if (nam_fully_bypassed) {
            nam_processor_.advance_epoch_bypassed(mono_work_buffer_[chunk - 1]);
        } else {
            const bool need_crossfade = (nam_wet_blend_ < 1.0f || target_nam_wet < 1.0f);
            if (need_crossfade) {
                std::copy_n(mono_work_buffer_.data(), chunk, dry_scratch_buffer_.data());
            }
            nam_processor_.process_mono_in_place(mono_work_buffer_.data(), chunk, sr);
            if (need_crossfade) {
                for (std::uint32_t i = 0; i < chunk; ++i) {
                    if (nam_wet_blend_ < target_nam_wet) {
                        nam_wet_blend_ = std::min(target_nam_wet, nam_wet_blend_ + bypass_blend_step);
                    } else if (nam_wet_blend_ > target_nam_wet) {
                        nam_wet_blend_ = std::max(target_nam_wet, nam_wet_blend_ - bypass_blend_step);
                    }
                    mono_work_buffer_[i] =
                        dry_scratch_buffer_[i] * (1.0f - nam_wet_blend_) +
                        mono_work_buffer_[i] * nam_wet_blend_;
                }
            }
        }

        // 3. Cabinet IR convolution stage right after NAM with click-free Bypass crossfade
        const bool ir_fully_bypassed = (ir_wet_blend_ <= 0.0f && target_ir_wet <= 0.0f);
        if (ir_fully_bypassed) {
            ir_convolver_.advance_epoch_bypassed(mono_work_buffer_[chunk - 1]);
        } else {
            const bool need_crossfade = (ir_wet_blend_ < 1.0f || target_ir_wet < 1.0f);
            if (need_crossfade) {
                std::copy_n(mono_work_buffer_.data(), chunk, dry_scratch_buffer_.data());
            }
            ir_convolver_.process_mono_in_place(mono_work_buffer_.data(), chunk, sr);
            if (need_crossfade) {
                for (std::uint32_t i = 0; i < chunk; ++i) {
                    if (ir_wet_blend_ < target_ir_wet) {
                        ir_wet_blend_ = std::min(target_ir_wet, ir_wet_blend_ + bypass_blend_step);
                    } else if (ir_wet_blend_ > target_ir_wet) {
                        ir_wet_blend_ = std::max(target_ir_wet, ir_wet_blend_ - bypass_blend_step);
                    }
                    mono_work_buffer_[i] =
                        dry_scratch_buffer_[i] * (1.0f - ir_wet_blend_) +
                        mono_work_buffer_[i] * ir_wet_blend_;
                }
            }
        }

        // 3.5. End-of-chain Studio Noise Gate (cuts pickup hum + SPICE/NAM hiss cleanly)
        noise_gate_.process_mono_in_place(mono_work_buffer_.data(), chunk, sr);

        // 4. Smoothed Output Gain + synchronized A/B Switch (with optional loudness compensation)
        //    + FFT capture + WAV recorder tap + stereo output write
        const bool ab_comp_enabled = ab_auto_level_.load(std::memory_order_relaxed);
        const float env_coeff = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.25)));
        const float comp_coeff = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.08)));

        for (std::uint32_t i = 0; i < chunk; ++i) {
            smoothed_output_gain_ += (target_out_gain - smoothed_output_gain_) * gain_smooth_coeff;
            const float circuit_out = sanitize_sample(mono_work_buffer_[i] * smoothed_output_gain_);
            circuit_fft_buffer_[i] = circuit_out;

            const float ref_raw = reference_buffer_[i];
            if (ab_comp_enabled && std::fabs(ref_raw) > 1.0e-5f && std::fabs(circuit_out) > 1.0e-5f) {
                ab_circuit_env_ += (std::fabs(circuit_out) - ab_circuit_env_) * env_coeff;
                ab_ref_env_ += (std::fabs(ref_raw) - ab_ref_env_) * env_coeff;
                const float desired_gain = (ab_ref_env_ > 1.0e-4f)
                                               ? std::clamp(ab_circuit_env_ / ab_ref_env_, 0.25f, 4.0f)
                                               : 1.0f;
                ab_ref_comp_gain_ += (desired_gain - ab_ref_comp_gain_) * comp_coeff;
            } else if (!ab_comp_enabled) {
                ab_ref_comp_gain_ += (1.0f - ab_ref_comp_gain_) * comp_coeff;
            }
            const float ref_matched = ref_raw * ab_ref_comp_gain_;

            if (ab_ref_blend_ < target_ab_ref) {
                ab_ref_blend_ = std::min(target_ab_ref, ab_ref_blend_ + source_blend_step);
            } else if (ab_ref_blend_ > target_ab_ref) {
                ab_ref_blend_ = std::max(target_ab_ref, ab_ref_blend_ - source_blend_step);
            }

            const float ab_out =
                circuit_out * (1.0f - ab_ref_blend_) + ref_matched * ab_ref_blend_;
            float mono_out = monitor_enabled ? sanitize_sample(ab_out) : 0.0f;

            // Optional synthesized multimeter continuity beep (lock-free, zero allocs)
            std::uint32_t beep_rem = continuity_beep_samples_.load(std::memory_order_relaxed);
            if (beep_rem > 0U) {
                constexpr double kBeepHz = 2400.0;
                constexpr double kTwoPi = 6.28318530717958647692;
                const float beep_env = (beep_rem < 240U) ? (static_cast<float>(beep_rem) / 240.0f) : 1.0f;
                const float beep_sig = static_cast<float>(std::sin(continuity_beep_phase_)) * 0.14f * beep_env;
                continuity_beep_phase_ += kTwoPi * kBeepHz / sr;
                if (continuity_beep_phase_ >= kTwoPi) continuity_beep_phase_ -= kTwoPi;
                mono_out = std::clamp(mono_out + beep_sig, -0.98f, 0.98f);
                continuity_beep_samples_.store(beep_rem - 1U, std::memory_order_relaxed);
            }
            recorder_scratch_buffer_[i] = mono_out;

            const float abs_out = std::fabs(mono_out);
            out_peak = std::max(out_peak, abs_out);
            out_sum_sq += static_cast<double>(mono_out) * static_cast<double>(mono_out);

            if (output != nullptr && output_channels > 0) {
                float* frame_out =
                    output + static_cast<std::size_t>(offset + i) * output_channels;
                for (std::uint32_t ch = 0; ch < output_channels; ++ch) {
                    frame_out[ch] = mono_out;
                }
            }
        }

        // Push synchronized Your Circuit & Reference streams into lock-free FFT ring & WAV recorder.
        spectrum_analyzer_.push_samples(circuit_fft_buffer_.data(), reference_buffer_.data(), chunk);
        wav_recorder_.push_samples_rt(recorder_scratch_buffer_.data(), chunk);

        offset += chunk;
    }

    di_player_.end_block();

    const float inv_frames = 1.0f / static_cast<float>(frame_count);
    const float in_rms = std::sqrt(static_cast<float>(in_sum_sq) * inv_frames);
    const float out_rms = std::sqrt(static_cast<float>(out_sum_sq) * inv_frames);

    input_meter_.update_block(in_peak, in_rms, frame_count);
    output_meter_.update_block(out_peak, out_rms, frame_count);
}

MeterSnapshot Engine::input_meter() const noexcept {
    return input_meter_.snapshot();
}

MeterSnapshot Engine::output_meter() const noexcept {
    return output_meter_.snapshot();
}

void Engine::clear_clip_indicators() noexcept {
    input_meter_.clear_clip();
    output_meter_.clear_clip();
}

} // namespace tonegrid::dsp
