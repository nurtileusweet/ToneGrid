#include "tonegrid/dsp/di_player.hpp"

#include <algorithm>
#include <cmath>

namespace tonegrid::dsp {

DiPlayer::~DiPlayer() {
    active_clip_.store(nullptr, std::memory_order_release);
    active_ref_clip_.store(nullptr, std::memory_order_release);
    owned_clip_.reset();
    owned_ref_clip_.reset();
    retired_clips_.clear();
}

void DiPlayer::load_clip(std::unique_ptr<DiClip> clip) {
    if (clip && clip->sample_rate == 0) {
        clip->sample_rate = 48000;
    }

    const DiClip* new_ptr = clip.get();
    const std::uint64_t total_frames = clip ? static_cast<std::uint64_t>(clip->samples.size()) : 0;
    const std::uint32_t clip_sr = clip ? clip->sample_rate : 0;

    playing_.store(false, std::memory_order_relaxed);
    pending_seek_frame_.store(0, std::memory_order_release);
    active_clip_.store(new_ptr, std::memory_order_release);

    published_frame_.store(0, std::memory_order_relaxed);
    published_total_frames_.store(total_frames, std::memory_order_relaxed);
    published_clip_sr_.store(clip_sr, std::memory_order_relaxed);

    if (owned_clip_) {
        const std::uint64_t epoch_now = completed_epoch_.load(std::memory_order_acquire);
        retired_clips_.push_back(RetiredClip{
            .clip = std::move(owned_clip_),
            .retire_after_epoch = epoch_now + 2,
        });
    }

    owned_clip_ = std::move(clip);
    reclaim_retired();
}

void DiPlayer::clear_clip() {
    load_clip(nullptr);
}

void DiPlayer::load_reference_clip(std::unique_ptr<DiClip> clip) {
    if (clip && clip->sample_rate == 0) {
        clip->sample_rate = 48000;
    }
    const DiClip* new_ptr = clip.get();
    active_ref_clip_.store(new_ptr, std::memory_order_release);

    if (owned_ref_clip_) {
        const std::uint64_t epoch_now = completed_epoch_.load(std::memory_order_acquire);
        retired_clips_.push_back(RetiredClip{
            .clip = std::move(owned_ref_clip_),
            .retire_after_epoch = epoch_now + 2,
        });
    }
    owned_ref_clip_ = std::move(clip);
    reclaim_retired();
}

void DiPlayer::clear_reference_clip() {
    load_reference_clip(nullptr);
}

void DiPlayer::reclaim_retired() noexcept {
    if (retired_clips_.empty()) {
        return;
    }
    const std::uint64_t current_epoch = completed_epoch_.load(std::memory_order_acquire);
    std::erase_if(retired_clips_, [current_epoch](const RetiredClip& entry) {
        return current_epoch >= entry.retire_after_epoch;
    });
}

void DiPlayer::reclaim_all_stopped() noexcept {
    retired_clips_.clear();
}

void DiPlayer::play() noexcept {
    if (active_clip_.load(std::memory_order_acquire) != nullptr &&
        published_total_frames_.load(std::memory_order_relaxed) > 0) {
        playing_.store(true, std::memory_order_relaxed);
    }
}

void DiPlayer::pause() noexcept {
    playing_.store(false, std::memory_order_relaxed);
}

void DiPlayer::stop() noexcept {
    playing_.store(false, std::memory_order_relaxed);
    pending_seek_frame_.store(0, std::memory_order_release);
    published_frame_.store(0, std::memory_order_relaxed);
}

void DiPlayer::set_looping(bool enabled) noexcept {
    looping_.store(enabled, std::memory_order_relaxed);
}

void DiPlayer::seek_normalized(float position_0_to_1) noexcept {
    const std::uint64_t total = published_total_frames_.load(std::memory_order_relaxed);
    if (total == 0) {
        return;
    }
    const float clamped = std::clamp(position_0_to_1, 0.0f, 1.0f);
    const auto target = static_cast<std::int64_t>(
        std::min<double>(static_cast<double>(total - 1),
                         static_cast<double>(clamped) * static_cast<double>(total)));
    pending_seek_frame_.store(target, std::memory_order_release);
    published_frame_.store(static_cast<std::uint64_t>(target), std::memory_order_relaxed);
}

bool DiPlayer::is_playing() const noexcept {
    return playing_.load(std::memory_order_relaxed);
}

bool DiPlayer::is_looping() const noexcept {
    return looping_.load(std::memory_order_relaxed);
}

DiPlaybackStatus DiPlayer::status() const noexcept {
    const std::uint64_t total = published_total_frames_.load(std::memory_order_relaxed);
    return DiPlaybackStatus{
        .has_clip = (active_clip_.load(std::memory_order_acquire) != nullptr) && (total > 0),
        .has_reference_clip = (active_ref_clip_.load(std::memory_order_acquire) != nullptr),
        .playing = playing_.load(std::memory_order_relaxed),
        .looping = looping_.load(std::memory_order_relaxed),
        .current_frame = published_frame_.load(std::memory_order_relaxed),
        .total_frames = total,
        .clip_sample_rate = published_clip_sr_.load(std::memory_order_relaxed),
    };
}

void DiPlayer::begin_block() noexcept {
    block_clip_ = active_clip_.load(std::memory_order_acquire);
    block_ref_clip_ = active_ref_clip_.load(std::memory_order_acquire);
    block_playing_ = playing_.load(std::memory_order_relaxed);
    block_looping_ = looping_.load(std::memory_order_relaxed);
    block_ref_rate_ratio_ =
        (block_ref_clip_ != nullptr && block_clip_ != nullptr && block_clip_->sample_rate > 0)
            ? (static_cast<double>(block_ref_clip_->sample_rate) /
               static_cast<double>(block_clip_->sample_rate))
            : 1.0;
    if (block_clip_ != last_clip_) {
        last_clip_ = block_clip_;
        playhead_ = 0.0;
    }

    const std::int64_t seek_req = pending_seek_frame_.exchange(-1, std::memory_order_acq_rel);
    if (seek_req >= 0) {
        if (block_clip_ != nullptr && !block_clip_->samples.empty()) {
            const auto max_idx = static_cast<std::int64_t>(block_clip_->samples.size() - 1);
            playhead_ = static_cast<double>(std::min(seek_req, max_idx));
        } else {
            playhead_ = 0.0;
        }
    }
}

float DiPlayer::next_sample(double engine_sample_rate, float* out_reference_sample) noexcept {
    if (out_reference_sample != nullptr) {
        *out_reference_sample = 0.0f;
    }
    if (!block_playing_ || block_clip_ == nullptr || block_clip_->samples.empty()) {
        return 0.0f;
    }

    const auto& samples = block_clip_->samples;
    const std::size_t count = samples.size();
    const bool loop = block_looping_;

    if (playhead_ >= static_cast<double>(count)) {
        if (loop) {
            playhead_ = std::fmod(playhead_, static_cast<double>(count));
        } else {
            playhead_ = 0.0;
            block_playing_ = false;
            playing_.store(false, std::memory_order_relaxed);
            return 0.0f;
        }
    }

    const auto idx0 = static_cast<std::size_t>(playhead_);
    const double frac = playhead_ - static_cast<double>(idx0);

    std::size_t idx1 = idx0 + 1;
    if (idx1 >= count) {
        idx1 = loop ? 0 : (count - 1);
    }

    const float s0 = samples[idx0];
    const float s1 = samples[idx1];
    const float sample = s0 + static_cast<float>(frac) * (s1 - s0);

    // Sample synchronized reference pedal clip at the exact same timestamp!
    if (out_reference_sample != nullptr &&
        block_ref_clip_ != nullptr && !block_ref_clip_->samples.empty()) {
        const auto& r_samples = block_ref_clip_->samples;
        const std::size_t r_count = r_samples.size();
        double r_pos = playhead_ * block_ref_rate_ratio_;
        if (r_pos >= static_cast<double>(r_count)) {
            r_pos = loop ? std::fmod(r_pos, static_cast<double>(r_count)) : -1.0;
        }
        if (r_pos >= 0.0) {
            const auto r0 = static_cast<std::size_t>(r_pos);
            const double r_frac = r_pos - static_cast<double>(r0);
            const std::size_t r1 = (r0 + 1 < r_count) ? (r0 + 1) : (loop ? 0 : (r_count - 1));
            *out_reference_sample = r_samples[r0] + static_cast<float>(r_frac) * (r_samples[r1] - r_samples[r0]);
        }
    }

    const double sr = (engine_sample_rate > 0.0) ? engine_sample_rate : 48000.0;
    const double step = static_cast<double>(block_clip_->sample_rate) / sr;
    playhead_ += step;

    if (playhead_ >= static_cast<double>(count)) {
        if (loop) {
            playhead_ = std::fmod(playhead_, static_cast<double>(count));
        } else {
            playhead_ = 0.0;
            block_playing_ = false;
            playing_.store(false, std::memory_order_relaxed);
        }
    }

    return sample;
}

void DiPlayer::end_block() noexcept {
    if (block_clip_ != nullptr && !block_clip_->samples.empty()) {
        const auto pos = static_cast<std::uint64_t>(
            std::clamp(playhead_, 0.0, static_cast<double>(block_clip_->samples.size() - 1)));
        published_frame_.store(pos, std::memory_order_relaxed);
    } else {
        published_frame_.store(0, std::memory_order_relaxed);
    }

    block_clip_ = nullptr;
    block_ref_clip_ = nullptr;
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

} // namespace tonegrid::dsp
