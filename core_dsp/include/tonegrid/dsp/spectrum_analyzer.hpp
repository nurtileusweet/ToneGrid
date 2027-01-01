#pragma once

#include <array>
#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>

namespace tonegrid::dsp {

// Lock-free dual-channel FFT spectrum analyzer (Your Circuit vs Original Reference).
// Audio thread pushes samples into a fixed power-of-2 ring buffer (zero allocations, zero locks).
// UI thread computes Hann-windowed radix-2 FFT magnitudes & band-by-band dB deltas.
class SpectrumAnalyzer {
public:
    static constexpr std::size_t kFftSize = 2048;
    static constexpr std::size_t kNumLogBins = 64;
    static constexpr std::size_t kNumSummaryBands = 5;

    static_assert((kFftSize & (kFftSize - 1)) == 0, "kFftSize must be power of 2");
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                  "SpectrumAnalyzer requires lock-free atomic<uint32_t>");

    struct BandDelta {
        const char* name = "";
        float min_hz = 0.0f;
        float max_hz = 0.0f;
        float circuit_db = -96.0f;
        float reference_db = -96.0f;
        float delta_db = 0.0f; // circuit_db - reference_db
    };

    struct SpectrumSnapshot {
        std::array<float, kNumLogBins> freqs_hz{};
        std::array<float, kNumLogBins> circuit_db{};
        std::array<float, kNumLogBins> reference_db{};
        std::array<BandDelta, kNumSummaryBands> bands{};
        bool has_reference_signal = false;
    };

    SpectrumAnalyzer();

    void reset() noexcept;

    // Audio thread ONLY: lock-free, allocation-free sample capture.
    void push_samples(
        const float* circuit_samples,
        const float* reference_samples,
        std::uint32_t frame_count) noexcept;

    // UI thread: computes smoothed FFT magnitude curves & frequency band deltas.
    void compute_snapshot(double sample_rate, SpectrumSnapshot& out_snapshot);

private:
    std::array<float, kFftSize> circuit_ring_{};
    std::array<float, kFftSize> reference_ring_{};
    std::atomic<std::uint32_t> write_index_{0};

    // UI-thread smoothing state & pre-allocated zero-malloc FFT tables
    std::array<float, kNumLogBins> smoothed_circuit_db_{};
    std::array<float, kNumLogBins> smoothed_reference_db_{};
    std::array<float, kNumLogBins> cached_freqs_hz_{};
    std::array<double, kFftSize> hann_window_{};
    std::array<std::uint16_t, kFftSize> bit_rev_{};
    std::array<std::complex<double>, kFftSize> fft_workspace_{};
    bool initialized_smoothing_ = false;
};

} // namespace tonegrid::dsp
