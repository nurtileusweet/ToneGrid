#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tonegrid::dsp {

// Lock-free SPSC real-time mono/stereo output recorder + standard 24-bit PCM / 32-bit float WAV exporter.
// Audio thread pushes processed mono samples into a fixed power-of-2 ring buffer (zero allocations, zero locks).
// UI thread calls drain_to_storage() periodically and save_wav() when finished.
class WavRecorder {
public:
    static constexpr std::size_t kRingSize = 65536; // ~1.36 sec of SPSC burst buffering at 48 kHz

    static_assert((kRingSize & (kRingSize - 1)) == 0, "kRingSize must be power of 2");
    static_assert(std::atomic<bool>::is_always_lock_free, "WavRecorder requires lock-free atomic<bool>");
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                  "WavRecorder requires lock-free atomic<uint32_t>");

    WavRecorder();

    // UI thread controls
    void start_recording(double sample_rate);
    void stop_recording();
    void clear();

    // UI thread: call once per UI frame while recording to drain SPSC ring into storage vector.
    void drain_to_storage();

    [[nodiscard]] bool is_recording() const noexcept {
        return recording_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::size_t recorded_frames() const noexcept { return storage_.size(); }
    [[nodiscard]] double recorded_seconds() const noexcept {
        return (sample_rate_ > 0.0) ? (static_cast<double>(storage_.size()) / sample_rate_) : 0.0;
    }
    [[nodiscard]] std::uint32_t sample_rate() const noexcept {
        return static_cast<std::uint32_t>(sample_rate_);
    }
    [[nodiscard]] std::uint64_t dropped_samples() const noexcept {
        return dropped_samples_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] const std::vector<float>& samples() const noexcept { return storage_; }

    // Writes the recorded audio as a standard 24-bit PCM stereo (or mono) RIFF/WAVE file.
    [[nodiscard]] bool save_wav_24bit(
        const std::filesystem::path& file_path,
        std::string& out_error,
        bool stereo_duplicate = true) const;

    // Audio thread ONLY: strictly lock-free and allocation-free.
    void push_samples_rt(const float* mono_samples, std::uint32_t frame_count) noexcept;

private:
    std::vector<float> ring_; // Pre-allocated once to kRingSize in constructor (keeps Engine small on stack)
    std::atomic<std::uint32_t> write_pos_{0};
    std::atomic<std::uint32_t> read_pos_{0};
    std::atomic<bool> recording_{false};
    std::atomic<std::uint64_t> dropped_samples_{0};

    // UI-thread-only storage
    double sample_rate_ = 48000.0;
    std::vector<float> storage_;
};

} // namespace tonegrid::dsp
