#pragma once

#include <atomic>
#include <cstdint>

namespace tonegrid::dsp {

// Studio-grade, lock-free, allocation-free guitar Noise Gate with hysteresis,
// fast attack (preserves pick transients), hold timer, and smooth exponential release.
class NoiseGate {
public:
    NoiseGate() = default;

    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_enabled(bool enabled) noexcept;
    [[nodiscard]] bool enabled() const noexcept;

    // Threshold in dBFS (-80 .. -10 dB). Gate opens above threshold, closes below (threshold - hysteresis).
    void set_threshold_db(float db) noexcept;
    [[nodiscard]] float threshold_db() const noexcept;

    void set_attack_ms(float ms) noexcept;
    [[nodiscard]] float attack_ms() const noexcept;

    void set_hold_ms(float ms) noexcept;
    [[nodiscard]] float hold_ms() const noexcept;

    void set_release_ms(float ms) noexcept;
    [[nodiscard]] float release_ms() const noexcept;

    void set_hysteresis_db(float db) noexcept;
    [[nodiscard]] float hysteresis_db() const noexcept;

    // Floor attenuation when closed (e.g. -72 dB).
    void set_range_db(float db) noexcept;
    [[nodiscard]] float range_db() const noexcept;

    // Telemetry for UI meter (0 dB = fully open, negative dB = attenuating).
    [[nodiscard]] float current_gain_db() const noexcept;
    [[nodiscard]] bool is_open() const noexcept;

    // Real-time audio thread processing (strictly lock-free and allocation-free).
    void process_mono_in_place(float* mono_samples, std::uint32_t frame_count, double sample_rate) noexcept;

private:
    double sample_rate_ = 48000.0;

    std::atomic<bool> enabled_{false};
    std::atomic<float> threshold_db_{-48.0f};
    std::atomic<float> attack_ms_{1.5f};
    std::atomic<float> hold_ms_{35.0f};
    std::atomic<float> release_ms_{80.0f};
    std::atomic<float> hysteresis_db_{4.0f};
    std::atomic<float> range_db_{-72.0f};

    std::atomic<float> telemetry_gain_db_{0.0f};
    std::atomic<bool> telemetry_open_{true};

    // Audio-thread only state
    float detector_env_ = 0.0f;
    float gain_ = 1.0f;
    bool gate_open_ = true;
    std::uint32_t hold_remaining_samples_ = 0;
};

} // namespace tonegrid::dsp
