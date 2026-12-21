#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace tonegrid::dsp {

struct NamModelInfo {
    bool loaded = false;
    std::string architecture;
    double expected_sample_rate = -1.0;
    int input_channels = 0;
    int output_channels = 0;
};

// Lock-free, real-time safe wrapper around NeuralAmpModelerCore.
// Heavy file parsing and prewarming can run on a background thread via prepare_from_file(),
// then be installed lock-free into the audio path via install_prepared().
class NamProcessor {
public:
    static constexpr std::uint32_t kMaxChunkFrames = 512;

    struct ModelSlot;

    struct PreparedModel {
        std::unique_ptr<ModelSlot> slot;
        NamModelInfo info{};
        double prepared_sample_rate = 48000.0;

        PreparedModel();
        ~PreparedModel();
        PreparedModel(PreparedModel&&) noexcept;
        PreparedModel& operator=(PreparedModel&&) noexcept;
        PreparedModel(const PreparedModel&) = delete;
        PreparedModel& operator=(const PreparedModel&) = delete;

        [[nodiscard]] bool valid() const noexcept;
    };

    NamProcessor();
    ~NamProcessor();

    NamProcessor(const NamProcessor&) = delete;
    NamProcessor& operator=(const NamProcessor&) = delete;

    // Background-thread safe: loads, instantiates, and prewarms a .nam model with zero shared state.
    [[nodiscard]] static bool prepare_from_file(
        const std::filesystem::path& file_path,
        double sample_rate,
        PreparedModel& out_model,
        std::string& out_error);

    // Call ONLY when the audio stream is stopped (or before starting).
    void prepare(double sample_rate, std::uint32_t max_block_size);

    // UI thread: instantaneously installs a pre-prepared model via atomic pointer swap.
    void install_prepared(PreparedModel&& prepared);

    // Convenience synchronous wrapper (prepare_from_file + install_prepared).
    bool load_from_file(const std::filesystem::path& file_path, std::string& out_error);
    void unload();

    // UI thread: call periodically to free previously swapped-out models safely.
    void reclaim_retired() noexcept;

    // UI thread ONLY when audio stream is guaranteed stopped.
    void reclaim_all_stopped() noexcept;

    [[nodiscard]] NamModelInfo info() const;
    [[nodiscard]] bool is_loaded_rt() const noexcept;

    // Audio thread ONLY: strictly lock-free and allocation-free.
    void process_mono_in_place(
        float* mono_samples,
        std::uint32_t frame_count,
        double sample_rate) noexcept;

    // Audio thread ONLY: advance epoch when bypassed so retired models still reclaim cleanly.
    void advance_epoch_bypassed(float last_output_sample) noexcept;

private:
    struct RetiredSlot {
        std::unique_ptr<ModelSlot> slot;
        std::uint64_t retire_after_epoch = 0;
    };

    static_assert(std::atomic<ModelSlot*>::is_always_lock_free,
                  "NamProcessor requires lock-free atomic pointer");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "NamProcessor requires lock-free atomic<uint64_t>");

    void publish_slot(std::unique_ptr<ModelSlot> new_slot, NamModelInfo new_info);

    double sample_rate_ = 48000.0;
    NamModelInfo info_{};

    // UI thread owned memory (never touched by audio thread).
    std::unique_ptr<ModelSlot> owned_slot_;
    std::vector<RetiredSlot> retired_slots_;

    // Shared lock-free atomics between UI and audio thread.
    std::atomic<ModelSlot*> active_slot_{nullptr};
    std::atomic<std::uint64_t> completed_epoch_{0};

    // Audio-thread-only anti-click crossfade state on hot-swap.
    ModelSlot* last_audio_slot_ = nullptr;
    float swap_fade_progress_ = 1.0f;
    float swap_from_sample_ = 0.0f;
    float last_output_sample_ = 0.0f;
};

} // namespace tonegrid::dsp
