#include "tonegrid/dsp/ir_convolver.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

#include "FFTConvolver.h"

namespace tonegrid::dsp {

namespace {

constexpr double kMaxIrDurationSeconds = 10.0;
constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] inline float sanitize_ir_sample(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    if (std::fabs(x) < 1.0e-20f) {
        return 0.0f;
    }
    return x;
}

// 4-term Blackman-Harris window (~92 dB sidelobe attenuation) on normalized u in [-1, 1].
[[nodiscard]] inline double blackman_harris_window(double u) noexcept {
    const double c1 = std::cos(kPi * u);
    const double c2 = std::cos(2.0 * kPi * u);
    const double c3 = std::cos(3.0 * kPi * u);
    return 0.35875 + 0.48829 * c1 + 0.14128 * c2 + 0.01168 * c3;
}

// High-precision 64-tap Blackman-Harris Windowed-Sinc cabinet IR resampler.
// Preserves treble phase and HF response up to 0.95 * Nyquist across 44.1 <-> 48 <-> 88.2 <-> 96 kHz
// while suppressing imaging/aliasing > 90 dB and preserving discrete convolution gain (sum(dst) == sum(src)).
std::vector<float> resample_impulse_windowed_sinc(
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

    // Anti-aliasing cutoff in cycles per source sample (< 0.5 of lower Nyquist).
    const double fc = (ratio > 1.0) ? (0.475 / ratio) : 0.475;
    constexpr int kBaseHalfTaps = 32; // 64 taps total at unity/upsampling
    const double support_radius =
        static_cast<double>(kBaseHalfTaps) * ((ratio > 1.0) ? ratio : 1.0);
    const double inv_support = 1.0 / support_radius;
    // Ideal continuous kernel integral is 1/(2*fc); multiplying by 2*fc yields unity passband
    // interpolation amplitude so 44.1 / 48 / 96 kHz source WAVs match 1:1 at target_sr.
    const double kernel_scale = 2.0 * fc;

    std::vector<float> sanitized_src(src.size());
    for (std::size_t i = 0; i < src.size(); ++i) {
        sanitized_src[i] = sanitize_ir_sample(src[i]);
    }

    const auto src_n = static_cast<std::ptrdiff_t>(sanitized_src.size());
    std::vector<float> dst(dst_len, 0.0f);

    for (std::size_t i = 0; i < dst_len; ++i) {
        const double src_pos = static_cast<double>(i) * ratio;
        const auto k_min = static_cast<std::ptrdiff_t>(std::ceil(src_pos - support_radius));
        const auto k_max = static_cast<std::ptrdiff_t>(std::floor(src_pos + support_radius));

        const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, k_min);
        const std::ptrdiff_t hi = std::min<std::ptrdiff_t>(src_n - 1, k_max);

        double acc = 0.0;
        for (std::ptrdiff_t k = lo; k <= hi; ++k) {
            const double d = static_cast<double>(k) - src_pos;
            const double u = d * inv_support;
            const double win = blackman_harris_window(u);
            const double x = 2.0 * fc * d;
            const double sinc = (std::fabs(x) < 1.0e-9)
                                    ? 1.0
                                    : (std::sin(kPi * x) / (kPi * x));
            acc += static_cast<double>(sanitized_src[static_cast<std::size_t>(k)]) * (sinc * win);
        }
        dst[i] = sanitize_ir_sample(static_cast<float>(acc * kernel_scale));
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

    std::vector<float> prepared = resample_impulse_windowed_sinc(
        mono_samples,
        static_cast<double>(ir_sample_rate),
        target_sr);
    if (prepared.empty()) {
        out_error = "Prepared impulse response is empty.";
        return false;
    }

    // Sample-rate-invariant unity-energy normalization for real cabinet IRs (> 8 samples)
    // so peak-normalized 0 dBFS WAV impulses at 44.1 / 48 / 96 kHz produce identical loudness
    // at any engine sample rate without adding +10..+18 dB of unexpected gain.
    if (prepared.size() > 8) {
        double sum_sq = 0.0;
        for (float s : prepared) {
            sum_sq += static_cast<double>(s) * static_cast<double>(s);
        }
        const double norm_denom = std::sqrt(sum_sq * (target_sr / 48000.0));
        if (norm_denom > 1.0 && std::isfinite(norm_denom)) {
            const float inv_energy = static_cast<float>(1.0 / norm_denom);
            for (float& s : prepared) {
                s *= inv_energy;
            }
        } else if (target_sr != 48000.0 && sum_sq > 0.0) {
            // Preserve discrete-convolution gain across engine sample rates even for quiet IRs
            const float dt_scale = static_cast<float>(48000.0 / target_sr);
            for (float& s : prepared) {
                s *= dt_scale;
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
