#include "tonegrid/dsp/di_looper.hpp"

#include <algorithm>
#include <cmath>

namespace tonegrid::dsp {

DiLooper::DiLooper()
    : buffer_(kMaxFrames, 0.0f) {}

void DiLooper::start_recording() noexcept {
    loop_frames_.store(0, std::memory_order_release);
    play_pos_.store(0, std::memory_order_release);
    clear_requested_.store(false, std::memory_order_relaxed);
    state_.store(static_cast<std::uint8_t>(LooperState::Recording), std::memory_order_release);
}

void DiLooper::stop_recording_and_play() noexcept {
    const auto st = state();
    if (st == LooperState::Recording) {
        const std::uint32_t len = loop_frames_.load(std::memory_order_acquire);
        play_pos_.store(0, std::memory_order_release);
        if (len >= 256U) {
            state_.store(static_cast<std::uint8_t>(LooperState::Playing), std::memory_order_release);
        } else {
            state_.store(static_cast<std::uint8_t>(LooperState::Empty), std::memory_order_release);
            loop_frames_.store(0, std::memory_order_release);
        }
    }
}

void DiLooper::toggle_play() noexcept {
    const auto st = state();
    if (st == LooperState::Playing) {
        state_.store(static_cast<std::uint8_t>(LooperState::Stopped), std::memory_order_release);
    } else if (st == LooperState::Stopped && loop_frames_.load(std::memory_order_acquire) >= 256U) {
        play_pos_.store(0, std::memory_order_release);
        state_.store(static_cast<std::uint8_t>(LooperState::Playing), std::memory_order_release);
    } else if (st == LooperState::Recording) {
        stop_recording_and_play();
    }
}

void DiLooper::stop() noexcept {
    const auto st = state();
    if (st == LooperState::Playing || st == LooperState::Recording) {
        const std::uint32_t len = loop_frames_.load(std::memory_order_acquire);
        play_pos_.store(0, std::memory_order_release);
        state_.store(
            static_cast<std::uint8_t>(len >= 256U ? LooperState::Stopped : LooperState::Empty),
            std::memory_order_release);
    }
}

void DiLooper::clear() noexcept {
    state_.store(static_cast<std::uint8_t>(LooperState::Empty), std::memory_order_release);
    loop_frames_.store(0, std::memory_order_release);
    play_pos_.store(0, std::memory_order_release);
    clear_requested_.store(true, std::memory_order_relaxed);
}

void DiLooper::process_rt(float* mono_samples, std::uint32_t frame_count, double sample_rate) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }

    const auto st = static_cast<LooperState>(state_.load(std::memory_order_acquire));
    const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
    const std::uint32_t max_rec_frames = static_cast<std::uint32_t>(
        std::min<std::size_t>(kMaxFrames, static_cast<std::size_t>(sr * 16.0)));

    if (st == LooperState::Recording) {
        std::uint32_t wp = loop_frames_.load(std::memory_order_relaxed);
        const std::uint32_t to_copy = std::min(frame_count, (wp < max_rec_frames) ? (max_rec_frames - wp) : 0U);
        for (std::uint32_t i = 0; i < to_copy; ++i) {
            const float s = mono_samples[i];
            buffer_[wp + i] = std::isfinite(s) ? s : 0.0f;
        }
        wp += to_copy;
        loop_frames_.store(wp, std::memory_order_release);
        play_pos_.store(wp, std::memory_order_relaxed);

        // Auto-transition to seamless playback when buffer reaches 16s cap
        if (wp >= max_rec_frames) {
            play_pos_.store(0, std::memory_order_release);
            state_.store(static_cast<std::uint8_t>(LooperState::Playing), std::memory_order_release);
        }
    } else if (st == LooperState::Playing) {
        const std::uint32_t len = loop_frames_.load(std::memory_order_acquire);
        if (len < 256U) {
            return;
        }
        // True overlap-add seam crossfade: effective loop length is (len - fade),
        // blending tail [eff_len .. len) smoothly into head [0 .. fade) so the tail is never played twice.
        const std::uint32_t fade = std::min<std::uint32_t>(
            len / 8U,
            static_cast<std::uint32_t>(std::max(16.0, sr * 0.005)));
        const std::uint32_t eff_len = (len > fade * 2U) ? (len - fade) : len;

        std::uint32_t rp = play_pos_.load(std::memory_order_relaxed) % eff_len;
        for (std::uint32_t i = 0; i < frame_count; ++i) {
            float sample = buffer_[rp];
            if (eff_len < len && rp < fade) {
                const float t = static_cast<float>(rp) / static_cast<float>(fade);
                const std::uint32_t tail_idx = eff_len + rp;
                sample = buffer_[rp] * t + buffer_[tail_idx] * (1.0f - t);
            }
            mono_samples[i] = sample;
            if (++rp >= eff_len) {
                rp = 0;
            }
        }
        play_pos_.store(rp, std::memory_order_relaxed);
    }
}

} // namespace tonegrid::dsp
