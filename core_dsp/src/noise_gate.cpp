#include "tonegrid/dsp/noise_gate.hpp"

#include <algorithm>
#include <cmath>

namespace tonegrid::dsp {

namespace {

[[nodiscard]] inline float db_to_lin(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

[[nodiscard]] inline float lin_to_db(float lin) noexcept {
    return (lin > 1.0e-6f) ? (20.0f * std::log10(lin)) : -120.0f;
}

} // namespace

void NoiseGate::prepare(double sample_rate) noexcept {
    sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
    reset();
}

void NoiseGate::reset() noexcept {
    detector_env_ = 0.0f;
    gain_ = 1.0f;
    gate_open_ = true;
    hold_remaining_samples_ = 0;
    telemetry_gain_db_.store(0.0f, std::memory_order_relaxed);
    telemetry_open_.store(true, std::memory_order_relaxed);
}

void NoiseGate::set_enabled(bool enabled) noexcept {
    enabled_.store(enabled, std::memory_order_relaxed);
}

bool NoiseGate::enabled() const noexcept {
    return enabled_.load(std::memory_order_relaxed);
}

void NoiseGate::set_threshold_db(float db) noexcept {
    threshold_db_.store(std::clamp(db, -80.0f, -10.0f), std::memory_order_relaxed);
}

float NoiseGate::threshold_db() const noexcept {
    return threshold_db_.load(std::memory_order_relaxed);
}

void NoiseGate::set_attack_ms(float ms) noexcept {
    attack_ms_.store(std::clamp(ms, 0.2f, 25.0f), std::memory_order_relaxed);
}

float NoiseGate::attack_ms() const noexcept {
    return attack_ms_.load(std::memory_order_relaxed);
}

void NoiseGate::set_hold_ms(float ms) noexcept {
    hold_ms_.store(std::clamp(ms, 0.0f, 300.0f), std::memory_order_relaxed);
}

float NoiseGate::hold_ms() const noexcept {
    return hold_ms_.load(std::memory_order_relaxed);
}

void NoiseGate::set_release_ms(float ms) noexcept {
    release_ms_.store(std::clamp(ms, 5.0f, 500.0f), std::memory_order_relaxed);
}

float NoiseGate::release_ms() const noexcept {
    return release_ms_.load(std::memory_order_relaxed);
}

void NoiseGate::set_hysteresis_db(float db) noexcept {
    hysteresis_db_.store(std::clamp(db, 0.0f, 12.0f), std::memory_order_relaxed);
}

float NoiseGate::hysteresis_db() const noexcept {
    return hysteresis_db_.load(std::memory_order_relaxed);
}

void NoiseGate::set_range_db(float db) noexcept {
    range_db_.store(std::clamp(db, -96.0f, -6.0f), std::memory_order_relaxed);
}

float NoiseGate::range_db() const noexcept {
    return range_db_.load(std::memory_order_relaxed);
}

float NoiseGate::current_gain_db() const noexcept {
    return telemetry_gain_db_.load(std::memory_order_relaxed);
}

bool NoiseGate::is_open() const noexcept {
    return telemetry_open_.load(std::memory_order_relaxed);
}

void NoiseGate::process_mono_in_place(
    float* mono_samples,
    std::uint32_t frame_count,
    double sample_rate) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }

    const double sr = (sample_rate > 0.0) ? sample_rate : sample_rate_;
    const bool is_on = enabled_.load(std::memory_order_relaxed);

    if (!is_on) {
        // Smoothly return gain to 1.0 when disabled so toggling never clicks.
        if (gain_ < 0.9999f) {
            const float recover = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.005)));
            for (std::uint32_t i = 0; i < frame_count; ++i) {
                gain_ += (1.0f - gain_) * recover;
                mono_samples[i] *= gain_;
            }
        } else {
            gain_ = 1.0f;
        }
        gate_open_ = true;
        telemetry_gain_db_.store(0.0f, std::memory_order_relaxed);
        telemetry_open_.store(true, std::memory_order_relaxed);
        return;
    }

    const float thresh_db = threshold_db_.load(std::memory_order_relaxed);
    const float hyst_db = hysteresis_db_.load(std::memory_order_relaxed);
    const float open_thresh = db_to_lin(thresh_db);
    const float close_thresh = db_to_lin(thresh_db - hyst_db);
    const float floor_gain = db_to_lin(range_db_.load(std::memory_order_relaxed));

    const float atk_s = std::max(0.0002f, attack_ms_.load(std::memory_order_relaxed) * 0.001f);
    const float rel_s = std::max(0.005f, release_ms_.load(std::memory_order_relaxed) * 0.001f);
    const auto hold_samples = static_cast<std::uint32_t>(
        std::max(0.0, hold_ms_.load(std::memory_order_relaxed) * 0.001 * sr));

    // Envelope detector: 0.4 ms attack, 15 ms release (tracks guitar amplitude smoothly without LF chatter).
    const float det_atk = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.0004)));
    const float det_rel = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * 0.015)));
    const float gain_atk = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * atk_s)));
    const float gain_rel = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(sr * rel_s)));

    for (std::uint32_t i = 0; i < frame_count; ++i) {
        const float x = mono_samples[i];
        const float ax = std::isfinite(x) ? std::fabs(x) : 0.0f;

        const float det_coeff = (ax > detector_env_) ? det_atk : det_rel;
        detector_env_ += (ax - detector_env_) * det_coeff;
        if (detector_env_ < 1.0e-15f) {
            detector_env_ = 0.0f;
        }

        if (gate_open_) {
            if (detector_env_ >= close_thresh) {
                hold_remaining_samples_ = hold_samples;
            } else if (hold_remaining_samples_ > 0) {
                --hold_remaining_samples_;
            } else {
                gate_open_ = false;
            }
        } else {
            if (detector_env_ >= open_thresh) {
                gate_open_ = true;
                hold_remaining_samples_ = hold_samples;
            }
        }

        const float target_gain = gate_open_ ? 1.0f : floor_gain;
        const float g_coeff = (target_gain > gain_) ? gain_atk : gain_rel;
        gain_ += (target_gain - gain_) * g_coeff;
        mono_samples[i] = x * gain_;
    }

    telemetry_gain_db_.store(lin_to_db(gain_), std::memory_order_relaxed);
    telemetry_open_.store(gate_open_, std::memory_order_relaxed);
}

} // namespace tonegrid::dsp
