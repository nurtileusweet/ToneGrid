#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace tonegrid::dsp {

struct MeterSnapshot {
    float peak_linear = 0.0f;
    float rms_linear = 0.0f;
    float peak_dbfs = -96.0f;
    float rms_dbfs = -96.0f;
    bool clipped = false;
};

[[nodiscard]] inline float linear_to_dbfs(float linear) noexcept {
    constexpr float kMinLinear = 1.58489319e-5f; // -96 dBFS
    if (!(linear > kMinLinear)) {
        return -96.0f;
    }
    return 20.0f * std::log10(linear);
}

// Lock-free, allocation-free VU / peak meter designed for single audio writer, UI reader.
class LevelMeter {
public:
    static_assert(std::atomic<float>::is_always_lock_free, "LevelMeter requires lock-free atomic<float>");
    static_assert(std::atomic<bool>::is_always_lock_free, "LevelMeter requires lock-free atomic<bool>");

    void prepare(double sample_rate) noexcept {
        sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
        reset();
    }

    void reset() noexcept {
        smoothed_peak_ = 0.0f;
        smoothed_rms_ = 0.0f;
        published_peak_.store(0.0f, std::memory_order_relaxed);
        published_rms_.store(0.0f, std::memory_order_relaxed);
        clipped_.store(false, std::memory_order_relaxed);
    }

    // Audio thread only: zero allocations, zero locks.
    void update_block(float block_peak, float block_rms, std::uint32_t frame_count) noexcept {
        if (frame_count == 0) {
            return;
        }

        const float dt = static_cast<float>(frame_count) / static_cast<float>(sample_rate_);
        constexpr float kPeakReleaseSec = 0.25f;
        constexpr float kRmsReleaseSec = 0.18f;

        const float peak_decay = std::exp(-dt / kPeakReleaseSec);
        const float rms_decay = std::exp(-dt / kRmsReleaseSec);

        if (block_peak >= smoothed_peak_) {
            smoothed_peak_ = block_peak;
        } else {
            smoothed_peak_ = smoothed_peak_ * peak_decay + block_peak * (1.0f - peak_decay);
            if (smoothed_peak_ < 1.0e-6f) {
                smoothed_peak_ = 0.0f;
            }
        }

        if (block_rms >= smoothed_rms_) {
            smoothed_rms_ = smoothed_rms_ * 0.35f + block_rms * 0.65f;
        } else {
            smoothed_rms_ = smoothed_rms_ * rms_decay + block_rms * (1.0f - rms_decay);
            if (smoothed_rms_ < 1.0e-6f) {
                smoothed_rms_ = 0.0f;
            }
        }

        published_peak_.store(smoothed_peak_, std::memory_order_relaxed);
        published_rms_.store(smoothed_rms_, std::memory_order_relaxed);

        if (block_peak >= 0.999f) {
            clipped_.store(true, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] MeterSnapshot snapshot() const noexcept {
        const float peak = published_peak_.load(std::memory_order_relaxed);
        const float rms = published_rms_.load(std::memory_order_relaxed);
        return MeterSnapshot{
            .peak_linear = peak,
            .rms_linear = rms,
            .peak_dbfs = linear_to_dbfs(peak),
            .rms_dbfs = linear_to_dbfs(rms),
            .clipped = clipped_.load(std::memory_order_relaxed),
        };
    }

    void clear_clip() noexcept {
        clipped_.store(false, std::memory_order_relaxed);
    }

private:
    double sample_rate_ = 48000.0;
    float smoothed_peak_ = 0.0f;
    float smoothed_rms_ = 0.0f;

    std::atomic<float> published_peak_{0.0f};
    std::atomic<float> published_rms_{0.0f};
    std::atomic<bool> clipped_{false};
};

} // namespace tonegrid::dsp
