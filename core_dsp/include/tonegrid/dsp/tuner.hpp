#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tonegrid::dsp {

struct TunerReading {
    bool valid = false;
    float frequency_hz = 0.0f;
    float cents = 0.0f; // -50.0 .. +50.0
    int midi_note = 0;
    std::array<char, 8> note_name{"--"};
    float confidence = 0.0f; // 0.0 .. 1.0
};

// Lock-free, zero-allocation real-time chromatic guitar/bass tuner (YIN pitch detector).
// Audio thread pushes mono input samples into a fixed power-of-2 ring buffer;
// UI thread runs YIN difference + cumulative mean normalized difference + parabolic interpolation.
// Supports 44.1 / 48 / 88.2 / 96 / 192 kHz down to bass E1 (41.2 Hz) via 8192-sample heap-preallocated ring.
class ChromaticTuner {
public:
    static constexpr std::size_t kBufferSize = 8192;

    static_assert((kBufferSize & (kBufferSize - 1)) == 0, "kBufferSize must be power of 2");
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                  "ChromaticTuner requires lock-free atomic<uint32_t>");

    ChromaticTuner();

    void reset() noexcept;

    // Audio thread ONLY: lock-free, allocation-free sample push.
    void push_samples(const float* mono_samples, std::uint32_t frame_count) noexcept;

    // UI thread: computes smoothed pitch, nearest note name, and cent offset (zero heap allocations).
    [[nodiscard]] TunerReading analyze(double sample_rate) noexcept;

private:
    static constexpr std::size_t kHalfSize = kBufferSize / 2;

    // Pre-allocated once in constructor to keep Engine small on the stack while supporting 192 kHz bass.
    std::vector<float> ring_;
    std::atomic<std::uint32_t> write_index_{0};

    // UI-thread pre-allocated YIN scratch buffers & smoothing state
    std::vector<float> window_buf_;
    std::vector<float> yin_buf_;
    float smoothed_freq_hz_ = 0.0f;
    bool has_lock_ = false;
};

} // namespace tonegrid::dsp
