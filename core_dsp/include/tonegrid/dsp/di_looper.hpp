#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tonegrid::dsp {

enum class LooperState : std::uint8_t {
    Empty = 0,
    Recording = 1,
    Playing = 2,
    Stopped = 3,
};

// Lock-free, zero-allocation Pre-Chain Dry DI Mini-Looper (up to 16 seconds at 48 kHz).
// Records dry guitar input right before the SPICE pedalboard chain and loops it seamlessly
// with a 5 ms crossfade so the player can put the guitar down and tweak knobs/mods with both hands.
class DiLooper {
public:
    static constexpr std::size_t kMaxFrames = 96000ULL * 16ULL; // Full 16s even at 96 kHz (~6 MB, allocated once)

    static_assert(std::atomic<std::uint8_t>::is_always_lock_free,
                  "DiLooper requires lock-free atomic<uint8_t>");
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                  "DiLooper requires lock-free atomic<uint32_t>");

    DiLooper();

    // UI thread controls (lock-free, no allocations)
    void start_recording() noexcept;
    void stop_recording_and_play() noexcept;
    void toggle_play() noexcept;
    void stop() noexcept;
    void clear() noexcept;

    [[nodiscard]] LooperState state() const noexcept {
        return static_cast<LooperState>(state_.load(std::memory_order_acquire));
    }
    [[nodiscard]] std::uint32_t loop_frames() const noexcept {
        return loop_frames_.load(std::memory_order_acquire);
    }
    [[nodiscard]] float progress_0_to_1() const noexcept {
        const std::uint32_t len = loop_frames_.load(std::memory_order_acquire);
        if (len == 0) return 0.0f;
        const std::uint32_t pos = play_pos_.load(std::memory_order_relaxed);
        return static_cast<float>(pos % len) / static_cast<float>(len);
    }
    [[nodiscard]] double loop_seconds(double sample_rate) const noexcept {
        const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
        return static_cast<double>(loop_frames_.load(std::memory_order_acquire)) / sr;
    }
    [[nodiscard]] static double max_seconds(double sample_rate) noexcept {
        const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
        return std::min(16.0, static_cast<double>(kMaxFrames) / sr);
    }

    // Audio thread ONLY: strictly lock-free and allocation-free.
    // - When Recording: captures `mono_samples` into internal loop buffer (passes live audio through).
    // - When Playing: replaces `mono_samples` with the looped dry DI (with seamless crossfade).
    void process_rt(float* mono_samples, std::uint32_t frame_count, double sample_rate) noexcept;

private:
    std::vector<float> buffer_; // Pre-allocated once to kMaxFrames in constructor
    std::atomic<std::uint8_t> state_{static_cast<std::uint8_t>(LooperState::Empty)};
    std::atomic<std::uint32_t> loop_frames_{0};
    std::atomic<std::uint32_t> play_pos_{0};
    std::atomic<bool> clear_requested_{false};
};

} // namespace tonegrid::dsp
