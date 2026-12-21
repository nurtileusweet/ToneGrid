#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tonegrid::dsp {

struct IrInfo {
    bool loaded = false;
    std::uint32_t source_sample_rate = 0;
    std::uint32_t active_sample_rate = 0;
    std::size_t source_frames = 0;
    std::size_t active_frames = 0;
};

// Lock-free, real-time safe cabinet impulse response convolver backed by HiFi-LoFi/FFTConvolver.
// Heavy resampling and FFT partition setup can run off-thread via prepare_impulse(),
// then be swapped into the audio path atomically via install_prepared().
class IrConvolver {
public:
    static constexpr std::uint32_t kMaxChunkFrames = 512;
    static constexpr std::size_t kPartitionBlockSize = 128;

    struct ConvolverSlot;

    struct PreparedIr {
        std::unique_ptr<ConvolverSlot> slot;
        std::vector<float> raw_source_samples;
        std::uint32_t raw_source_sample_rate = 0;
        double prepared_sample_rate = 48000.0;
        IrInfo info{};

        PreparedIr();
        ~PreparedIr();
        PreparedIr(PreparedIr&&) noexcept;
        PreparedIr& operator=(PreparedIr&&) noexcept;
        PreparedIr(const PreparedIr&) = delete;
        PreparedIr& operator=(const PreparedIr&) = delete;

        [[nodiscard]] bool valid() const noexcept;
    };

    IrConvolver();
    ~IrConvolver();

    IrConvolver(const IrConvolver&) = delete;
    IrConvolver& operator=(const IrConvolver&) = delete;

    // Background-thread safe: resamples and initializes FFTConvolver with zero shared state.
    [[nodiscard]] static bool prepare_impulse(
        std::vector<float> mono_samples,
        std::uint32_t ir_sample_rate,
        double engine_sample_rate,
        PreparedIr& out_ir,
        std::string& out_error);

    // Call ONLY when audio stream is stopped (or before starting).
    void prepare(double sample_rate);

    // UI thread: instantaneously installs a pre-prepared IR via atomic pointer swap.
    void install_prepared(PreparedIr&& prepared);

    // Convenience synchronous wrapper (prepare_impulse + install_prepared).
    bool load_impulse(
        std::vector<float> mono_samples,
        std::uint32_t ir_sample_rate,
        std::string& out_error);
    void unload();

    // UI thread: call periodically to reclaim retired convolver slots safely.
    void reclaim_retired() noexcept;

    // UI thread ONLY when audio stream is guaranteed stopped.
    void reclaim_all_stopped() noexcept;

    [[nodiscard]] IrInfo info() const;
    [[nodiscard]] bool is_loaded_rt() const noexcept;

    // Audio thread ONLY: strictly lock-free and allocation-free.
    void process_mono_in_place(
        float* mono_samples,
        std::uint32_t frame_count,
        double sample_rate) noexcept;

    // Audio thread ONLY: advance epoch when bypassed so retired slots still reclaim cleanly.
    void advance_epoch_bypassed(float last_output_sample) noexcept;

private:
    struct RetiredSlot {
        std::unique_ptr<ConvolverSlot> slot;
        std::uint64_t retire_after_epoch = 0;
    };

    static_assert(std::atomic<ConvolverSlot*>::is_always_lock_free,
                  "IrConvolver requires lock-free atomic pointer");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "IrConvolver requires lock-free atomic<uint64_t>");

    void publish_slot(std::unique_ptr<ConvolverSlot> new_slot, IrInfo new_info);

    double sample_rate_ = 48000.0;
    IrInfo info_{};

    // Kept on UI thread so changing device sample rate can rebuild the IR cleanly.
    std::vector<float> raw_source_samples_;
    std::uint32_t raw_source_sample_rate_ = 0;

    // UI thread owned memory (never accessed by audio thread).
    std::unique_ptr<ConvolverSlot> owned_slot_;
    std::vector<RetiredSlot> retired_slots_;

    // Shared lock-free atomics between UI and audio thread.
    std::atomic<ConvolverSlot*> active_slot_{nullptr};
    std::atomic<std::uint64_t> completed_epoch_{0};

    // Audio-thread-only anti-click crossfade state on hot-swap.
    ConvolverSlot* last_audio_slot_ = nullptr;
    float swap_fade_progress_ = 1.0f;
    float swap_from_sample_ = 0.0f;
    float last_output_sample_ = 0.0f;
};

} // namespace tonegrid::dsp
