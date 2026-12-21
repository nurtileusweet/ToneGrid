#include "tonegrid/dsp/ir_convolver.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "FFTConvolver.h"

namespace tonegrid::dsp {

namespace {

constexpr double kMaxIrDurationSeconds = 10.0;

[[nodiscard]] inline float sanitize_ir_sample(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    if (std::fabs(x) < 1.0e-20f) {
        return 0.0f;
    }
    return x;
}

std::vector<float> resample_impulse_linear(
    const std::vector<float>& src,
    double src_rate,
    double dst_rate) {
    if (src.empty()) {
        return {};
    }
    if (std::fabs(src_rate - dst_rate) < 1.0) {
        std::vector<float> copy(src.size());
        for (std::size_t i = 0; i < src.size(); ++i) {
            copy[i] = sanitize_ir_sample(src[i]);
        }
        return copy;
    }

    const double ratio = src_rate / dst_rate;
    const auto dst_len = std::max<std::size_t>(
        1,
        static_cast<std::size_t>(std::llround(static_cast<double>(src.size()) / ratio)));

    const float gain_scale = static_cast<float>(ratio);

    std::vector<float> dst(dst_len, 0.0f);
    for (std::size_t i = 0; i < dst_len; ++i) {
        const double src_pos = static_cast<double>(i) * ratio;
        const auto idx0 = static_cast<std::size_t>(src_pos);
        if (idx0 >= src.size()) {
            break;
        }
        const double frac = src_pos - static_cast<double>(idx0);
        const float s0 = sanitize_ir_sample(src[idx0]);
        const float s1 = (idx0 + 1 < src.size()) ? sanitize_ir_sample(src[idx0 + 1]) : 0.0f;
        dst[i] = (s0 + static_cast<float>(frac) * (s1 - s0)) * gain_scale;
    }
    return dst;
}

} // namespace

struct IrConvolver::ConvolverSlot {
    fftconvolver::FFTConvolver convolver;
    std::array<float, IrConvolver::kMaxChunkFrames> out_buffer{};
};

IrConvolver::PreparedIr::PreparedIr() = default;
IrConvolver::PreparedIr::~PreparedIr() = default;
IrConvolver::PreparedIr::PreparedIr(PreparedIr&&) noexcept = default;
IrConvolver::PreparedIr& IrConvolver::PreparedIr::operator=(PreparedIr&&) noexcept = default;

bool IrConvolver::PreparedIr::valid() const noexcept {
    return slot != nullptr;
}

IrConvolver::IrConvolver() = default;

IrConvolver::~IrConvolver() {
    active_slot_.store(nullptr, std::memory_order_release);
    owned_slot_.reset();
    retired_slots_.clear();
}

bool IrConvolver::prepare_impulse(
    std::vector<float> mono_samples,
    std::uint32_t ir_sample_rate,
    double engine_sample_rate,
    PreparedIr& out_ir,
    std::string& out_error) {
    out_ir = PreparedIr{};
    out_error.clear();

    if (mono_samples.empty()) {
        out_error = "Impulse response file contains 0 frames.";
        return false;
    }

    const double target_sr = (engine_sample_rate > 0.0) ? engine_sample_rate : 48000.0;
    if (ir_sample_rate == 0) {
        ir_sample_rate = static_cast<std::uint32_t>(std::llround(target_sr));
    }

    const double duration_sec =
        static_cast<double>(mono_samples.size()) / static_cast<double>(ir_sample_rate);
    if (duration_sec > kMaxIrDurationSeconds) {
        out_error = "Impulse response is longer than 10 seconds (select a cabinet IR WAV).";
        return false;
    }

    std::vector<float> prepared = resample_impulse_linear(
        mono_samples,
        static_cast<double>(ir_sample_rate),
        target_sr);
    if (prepared.empty()) {
        out_error = "Prepared impulse response is empty.";
        return false;
    }

    // Unity-energy normalization for real cabinet IRs (> 8 samples) so peak-normalized 0 dBFS
    // WAV impulses do not add +10..+18 dB of unexpected gain and clip the output stage.
    if (prepared.size() > 8) {
        double sum_sq = 0.0;
        for (float s : prepared) {
            sum_sq += static_cast<double>(s) * static_cast<double>(s);
        }
        const double l2_energy = std::sqrt(sum_sq);
        if (l2_energy > 1.0 && std::isfinite(l2_energy)) {
            const float inv_energy = static_cast<float>(1.0 / l2_energy);
            for (float& s : prepared) {
                s *= inv_energy;
            }
        }
    }

    auto slot = std::make_unique<ConvolverSlot>();
    if (!slot->convolver.init(kPartitionBlockSize, prepared.data(), prepared.size())) {
        out_error = "Failed to initialize FFTConvolver with impulse response.";
        return false;
    }

    out_ir.info = IrInfo{
        .loaded = true,
        .source_sample_rate = ir_sample_rate,
        .active_sample_rate = static_cast<std::uint32_t>(std::llround(target_sr)),
        .source_frames = mono_samples.size(),
        .active_frames = prepared.size(),
    };
    out_ir.slot = std::move(slot);
    out_ir.raw_source_samples = std::move(mono_samples);
    out_ir.raw_source_sample_rate = ir_sample_rate;
    out_ir.prepared_sample_rate = target_sr;
    return true;
}

void IrConvolver::prepare(double sample_rate) {
    sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
    if (!raw_source_samples_.empty() && raw_source_sample_rate_ > 0) {
        PreparedIr rebuilt;
        std::string ignored_error;
        if (prepare_impulse(raw_source_samples_, raw_source_sample_rate_, sample_rate_, rebuilt, ignored_error)) {
            publish_slot(std::move(rebuilt.slot), rebuilt.info);
        }
    }
    last_audio_slot_ = owned_slot_.get();
    swap_fade_progress_ = 1.0f;
    swap_from_sample_ = 0.0f;
    last_output_sample_ = 0.0f;
    reclaim_all_stopped();
}

void IrConvolver::install_prepared(PreparedIr&& prepared) {
    if (!prepared.valid()) {
        return;
    }

    if (std::fabs(prepared.prepared_sample_rate - sample_rate_) > 1.0 &&
        !prepared.raw_source_samples.empty()) {
        PreparedIr rebuilt;
        std::string ignored_error;
        if (prepare_impulse(
                prepared.raw_source_samples,
                prepared.raw_source_sample_rate,
                sample_rate_,
                rebuilt,
                ignored_error)) {
            prepared = std::move(rebuilt);
        }
    }

    raw_source_samples_ = std::move(prepared.raw_source_samples);
    raw_source_sample_rate_ = prepared.raw_source_sample_rate;
    publish_slot(std::move(prepared.slot), prepared.info);
}

bool IrConvolver::load_impulse(
    std::vector<float> mono_samples,
    std::uint32_t ir_sample_rate,
    std::string& out_error) {
    PreparedIr prepared;
    if (!prepare_impulse(std::move(mono_samples), ir_sample_rate, sample_rate_, prepared, out_error)) {
        return false;
    }
    install_prepared(std::move(prepared));
    return true;
}

void IrConvolver::unload() {
    raw_source_samples_.clear();
    raw_source_sample_rate_ = 0;
    publish_slot(nullptr, IrInfo{});
}

void IrConvolver::publish_slot(std::unique_ptr<ConvolverSlot> new_slot, IrInfo new_info) {
    ConvolverSlot* new_ptr = new_slot.get();
    active_slot_.store(new_ptr, std::memory_order_release);

    if (owned_slot_) {
        const std::uint64_t epoch_now = completed_epoch_.load(std::memory_order_acquire);
        retired_slots_.push_back(RetiredSlot{
            .slot = std::move(owned_slot_),
            .retire_after_epoch = epoch_now + 2,
        });
    }

    owned_slot_ = std::move(new_slot);
    info_ = new_info;
    reclaim_retired();
}

void IrConvolver::reclaim_retired() noexcept {
    if (retired_slots_.empty()) {
        return;
    }
    const std::uint64_t current_epoch = completed_epoch_.load(std::memory_order_acquire);
    std::erase_if(retired_slots_, [current_epoch](const RetiredSlot& entry) {
        return current_epoch >= entry.retire_after_epoch;
    });
}

void IrConvolver::reclaim_all_stopped() noexcept {
    retired_slots_.clear();
}

IrInfo IrConvolver::info() const {
    return info_;
}

bool IrConvolver::is_loaded_rt() const noexcept {
    return active_slot_.load(std::memory_order_acquire) != nullptr;
}

void IrConvolver::advance_epoch_bypassed(float last_output_sample) noexcept {
    last_audio_slot_ = active_slot_.load(std::memory_order_acquire);
    swap_fade_progress_ = 1.0f;
    last_output_sample_ = last_output_sample;
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

void IrConvolver::process_mono_in_place(
    float* mono_samples,
    std::uint32_t frame_count,
    double sample_rate) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }

    ConvolverSlot* slot = active_slot_.load(std::memory_order_acquire);
    if (slot != last_audio_slot_) {
        last_audio_slot_ = slot;
        swap_fade_progress_ = 0.0f;
        swap_from_sample_ = last_output_sample_;
    }

    if (slot != nullptr) {
        std::uint32_t offset = 0;
        while (offset < frame_count) {
            const std::uint32_t chunk = std::min(frame_count - offset, kMaxChunkFrames);
            slot->convolver.process(
                mono_samples + offset,
                slot->out_buffer.data(),
                static_cast<std::size_t>(chunk));

            for (std::uint32_t i = 0; i < chunk; ++i) {
                mono_samples[offset + i] = sanitize_ir_sample(slot->out_buffer[i]);
            }

            offset += chunk;
        }
    }

    // Smooth ~5 ms anti-click transition whenever an IR is swapped or unloaded mid-stream.
    if (swap_fade_progress_ < 1.0f) {
        const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
        const float step = 1.0f / std::max(1.0f, static_cast<float>(sr * 0.005));
        for (std::uint32_t i = 0; i < frame_count; ++i) {
            if (swap_fade_progress_ >= 1.0f) {
                break;
            }
            const float t = swap_fade_progress_;
            mono_samples[i] = swap_from_sample_ * (1.0f - t) + mono_samples[i] * t;
            swap_fade_progress_ = std::min(1.0f, swap_fade_progress_ + step);
        }
    }

    last_output_sample_ = mono_samples[frame_count - 1];
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

} // namespace tonegrid::dsp
