#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace tonegrid::dsp {

struct DiClip {
    std::vector<float> samples; // Mono float32 samples
    std::uint32_t sample_rate = 48000;
};

struct DiPlaybackStatus {
    bool has_clip = false;
    bool has_reference_clip = false;
    bool playing = false;
    bool looping = true;
    std::uint64_t current_frame = 0;
    std::uint64_t total_frames = 0;
    std::uint32_t clip_sample_rate = 0;
};

// Lock-free single-producer (UI thread) / single-consumer (audio thread) DI WAV player.
class DiPlayer {
public:
    static_assert(std::atomic<const DiClip*>::is_always_lock_free,
                  "DiPlayer requires lock-free atomic pointer");
    static_assert(std::atomic<bool>::is_always_lock_free,
                  "DiPlayer requires lock-free atomic<bool>");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "DiPlayer requires lock-free atomic<uint64_t>");
    static_assert(std::atomic<std::int64_t>::is_always_lock_free,
                  "DiPlayer requires lock-free atomic<int64_t>");

    DiPlayer() = default;
    ~DiPlayer();

    DiPlayer(const DiPlayer&) = delete;
    DiPlayer& operator=(const DiPlayer&) = delete;

    // UI thread: atomically publishes a new clip; old clips are retired safely without locks.
    void load_clip(std::unique_ptr<DiClip> clip);
    void clear_clip();

    // UI thread: synchronized reference pedal clip for A/B comparison (shares playhead with DI).
    void load_reference_clip(std::unique_ptr<DiClip> clip);
    void clear_reference_clip();
    [[nodiscard]] const DiClip* current_di_clip_ui() const noexcept { return owned_clip_.get(); }
    [[nodiscard]] const DiClip* current_ref_clip_ui() const noexcept { return owned_ref_clip_.get(); }

    // UI thread: call periodically (e.g. once per UI frame) to free retired clips
    // once the audio thread has completed subsequent callbacks.
    void reclaim_retired() noexcept;

    // UI thread ONLY when audio stream is guaranteed stopped.
    void reclaim_all_stopped() noexcept;

    // Lock-free transport controls (safe from UI thread at any time).
    void play() noexcept;
    void pause() noexcept;
    void stop() noexcept;
    void set_looping(bool enabled) noexcept;
    void seek_normalized(float position_0_to_1) noexcept;

    [[nodiscard]] bool is_playing() const noexcept;
    [[nodiscard]] bool is_looping() const noexcept;
    [[nodiscard]] DiPlaybackStatus status() const noexcept;

    // Audio thread ONLY: strictly lock-free and allocation-free.
    void begin_block() noexcept;
    [[nodiscard]] float next_sample(double engine_sample_rate, float* out_reference_sample = nullptr) noexcept;
    void end_block() noexcept;

private:
    struct RetiredClip {
        std::unique_ptr<DiClip> clip;
        std::uint64_t retire_after_epoch = 0;
    };

    // UI-thread-owned memory management (never accessed by audio thread).
    std::unique_ptr<DiClip> owned_clip_;
    std::unique_ptr<DiClip> owned_ref_clip_;
    std::vector<RetiredClip> retired_clips_;

    // Shared lock-free atomics between UI and audio thread.
    std::atomic<const DiClip*> active_clip_{nullptr};
    std::atomic<const DiClip*> active_ref_clip_{nullptr};
    std::atomic<std::uint64_t> completed_epoch_{0};
    std::atomic<bool> playing_{false};
    std::atomic<bool> looping_{true};
    std::atomic<std::int64_t> pending_seek_frame_{-1};

    std::atomic<std::uint64_t> published_frame_{0};
    std::atomic<std::uint64_t> published_total_frames_{0};
    std::atomic<std::uint32_t> published_clip_sr_{0};

    // Audio-thread-only playback state.
    const DiClip* block_clip_ = nullptr;
    const DiClip* block_ref_clip_ = nullptr;
    const DiClip* last_clip_ = nullptr;
    double playhead_ = 0.0;
    bool block_playing_ = false;
    bool block_looping_ = true;
    double block_ref_rate_ratio_ = 1.0;
};

} // namespace tonegrid::dsp
