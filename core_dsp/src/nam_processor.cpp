#include "tonegrid/dsp/nam_processor.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <utility>

#include "NAM/dsp.h"
#include "NAM/get_dsp.h"

namespace tonegrid::dsp {

namespace {

[[nodiscard]] inline float sanitize_nam_sample(double x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    if (std::fabs(x) < 1.0e-20) {
        return 0.0f;
    }
    return static_cast<float>(x);
}

} // namespace

struct NamProcessor::ModelSlot {
    static constexpr std::size_t kMaxChannels = 2;

    std::unique_ptr<nam::DSP> dsp;
    int in_channels = 1;
    int out_channels = 1;
    double output_gain_linear = 1.0; // Auto-normalized from model loudness metadata (-18 dBFS target)

    std::array<std::vector<NAM_SAMPLE>, kMaxChannels> in_buffers;
    std::array<std::vector<NAM_SAMPLE>, kMaxChannels> out_buffers;
    std::array<NAM_SAMPLE*, kMaxChannels> in_ptrs{};
    std::array<NAM_SAMPLE*, kMaxChannels> out_ptrs{};

    void prepare_buffers(double sample_rate, std::uint32_t max_chunk_frames) {
        if (!dsp) {
            return;
        }
        const std::size_t chunk_sz = std::max<std::size_t>(1, max_chunk_frames);
        for (std::size_t ch = 0; ch < kMaxChannels; ++ch) {
            in_buffers[ch].assign(chunk_sz, static_cast<NAM_SAMPLE>(0.0));
            out_buffers[ch].assign(chunk_sz, static_cast<NAM_SAMPLE>(0.0));
            in_ptrs[ch] = in_buffers[ch].data();
            out_ptrs[ch] = out_buffers[ch].data();
        }
        dsp->Reset(sample_rate, static_cast<int>(chunk_sz));
    }
};

NamProcessor::PreparedModel::PreparedModel() = default;
NamProcessor::PreparedModel::~PreparedModel() = default;
NamProcessor::PreparedModel::PreparedModel(PreparedModel&&) noexcept = default;
NamProcessor::PreparedModel& NamProcessor::PreparedModel::operator=(PreparedModel&&) noexcept = default;

bool NamProcessor::PreparedModel::valid() const noexcept {
    return slot != nullptr && slot->dsp != nullptr;
}

NamProcessor::NamProcessor() = default;

NamProcessor::~NamProcessor() {
    active_slot_.store(nullptr, std::memory_order_release);
    owned_slot_.reset();
    retired_slots_.clear();
}

bool NamProcessor::prepare_from_file(
    const std::filesystem::path& file_path,
    double sample_rate,
    PreparedModel& out_model,
    std::string& out_error) {
    out_model = PreparedModel{};
    out_error.clear();

    if (file_path.empty()) {
        out_error = "NAM file path is empty.";
        return false;
    }

    const double target_sr = (sample_rate > 0.0) ? sample_rate : 48000.0;

    try {
        nam::dspData data{};
        std::unique_ptr<nam::DSP> dsp = nam::get_dsp(file_path, data);
        if (!dsp) {
            out_error = "Failed to instantiate NAM DSP model.";
            return false;
        }

        const int in_ch = dsp->NumInputChannels();
        const int out_ch = dsp->NumOutputChannels();
        if (in_ch < 1 || out_ch < 1 ||
            std::cmp_greater(in_ch, ModelSlot::kMaxChannels) ||
            std::cmp_greater(out_ch, ModelSlot::kMaxChannels)) {
            out_error = "Unsupported NAM channel configuration (expected 1-2 in/out channels).";
            return false;
        }

        auto slot = std::make_unique<ModelSlot>();
        slot->in_channels = in_ch;
        slot->out_channels = out_ch;
        if (dsp->HasLoudness()) {
            const double loudness_db = dsp->GetLoudness();
            if (std::isfinite(loudness_db)) {
                // Official NAM plugin loudness normalization standard: target -18 dBFS.
                // Cap positive makeup at +3 dB so clean high-crest-factor amp captures do not clip peaks.
                constexpr double kTargetLoudnessDb = -18.0;
                const double norm_db = std::clamp(kTargetLoudnessDb - loudness_db, -24.0, 3.0);
                slot->output_gain_linear = std::pow(10.0, norm_db * 0.05);
            }
        }
        slot->dsp = std::move(dsp);
        slot->prepare_buffers(target_sr, kMaxChunkFrames);

        out_model.info = NamModelInfo{
            .loaded = true,
            .architecture = data.architecture.empty() ? "NAM" : data.architecture,
            .expected_sample_rate = slot->dsp->GetExpectedSampleRate(),
            .input_channels = in_ch,
            .output_channels = out_ch,
        };
        out_model.slot = std::move(slot);
        out_model.prepared_sample_rate = target_sr;
        return true;
    } catch (const std::exception& ex) {
        out_error = ex.what();
        return false;
    } catch (...) {
        out_error = "Unknown error while loading NAM model.";
        return false;
    }
}

void NamProcessor::prepare(double sample_rate, std::uint32_t /*max_block_size*/) {
    sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
    if (owned_slot_) {
        owned_slot_->prepare_buffers(sample_rate_, kMaxChunkFrames);
    }
    last_audio_slot_ = owned_slot_.get();
    swap_fade_progress_ = 1.0f;
    swap_from_sample_ = 0.0f;
    last_output_sample_ = 0.0f;
    reclaim_all_stopped();
}

void NamProcessor::install_prepared(PreparedModel&& prepared) {
    if (!prepared.valid()) {
        return;
    }
    if (std::fabs(prepared.prepared_sample_rate - sample_rate_) > 1.0) {
        prepared.slot->prepare_buffers(sample_rate_, kMaxChunkFrames);
    }
    publish_slot(std::move(prepared.slot), std::move(prepared.info));
}

bool NamProcessor::load_from_file(const std::filesystem::path& file_path, std::string& out_error) {
    PreparedModel prepared;
    if (!prepare_from_file(file_path, sample_rate_, prepared, out_error)) {
        return false;
    }
    install_prepared(std::move(prepared));
    return true;
}

void NamProcessor::unload() {
    publish_slot(nullptr, NamModelInfo{});
}

void NamProcessor::publish_slot(std::unique_ptr<ModelSlot> new_slot, NamModelInfo new_info) {
    ModelSlot* new_ptr = new_slot.get();
    active_slot_.store(new_ptr, std::memory_order_release);

    if (owned_slot_) {
        const std::uint64_t epoch_now = completed_epoch_.load(std::memory_order_acquire);
        retired_slots_.push_back(RetiredSlot{
            .slot = std::move(owned_slot_),
            .retire_after_epoch = epoch_now + 2,
        });
    }

    owned_slot_ = std::move(new_slot);
    info_ = std::move(new_info);
    reclaim_retired();
}

void NamProcessor::reclaim_retired() noexcept {
    if (retired_slots_.empty()) {
        return;
    }
    const std::uint64_t current_epoch = completed_epoch_.load(std::memory_order_acquire);
    std::erase_if(retired_slots_, [current_epoch](const RetiredSlot& entry) {
        return current_epoch >= entry.retire_after_epoch;
    });
}

void NamProcessor::reclaim_all_stopped() noexcept {
    retired_slots_.clear();
}

NamModelInfo NamProcessor::info() const {
    return info_;
}

bool NamProcessor::is_loaded_rt() const noexcept {
    return active_slot_.load(std::memory_order_acquire) != nullptr;
}

void NamProcessor::advance_epoch_bypassed(float last_output_sample) noexcept {
    last_audio_slot_ = active_slot_.load(std::memory_order_acquire);
    swap_fade_progress_ = 1.0f;
    last_output_sample_ = last_output_sample;
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

void NamProcessor::process_mono_in_place(
    float* mono_samples,
    std::uint32_t frame_count,
    double sample_rate) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }

    ModelSlot* slot = active_slot_.load(std::memory_order_acquire);
    if (slot != last_audio_slot_) {
        last_audio_slot_ = slot;
        swap_fade_progress_ = 0.0f;
        swap_from_sample_ = last_output_sample_;
    }

    if (slot != nullptr && slot->dsp != nullptr) {
        std::uint32_t offset = 0;
        while (offset < frame_count) {
            const std::uint32_t chunk = std::min(frame_count - offset, kMaxChunkFrames);

            for (std::uint32_t i = 0; i < chunk; ++i) {
                // Keep NAM input inside safe neural-net training headroom (1:1 up to +/-1.2, smooth knee above).
                double s_raw = static_cast<double>(mono_samples[offset + i]);
                if (!std::isfinite(s_raw)) {
                    s_raw = 0.0;
                } else if (std::fabs(s_raw) > 1.2) {
                    const double excess = (std::fabs(s_raw) - 1.2) / 0.8;
                    s_raw = std::copysign(1.2 + 0.8 * std::tanh(excess), s_raw);
                }
                const auto s = static_cast<NAM_SAMPLE>(s_raw);
                slot->in_buffers[0][i] = s;
                if (slot->in_channels > 1) {
                    slot->in_buffers[1][i] = s;
                }
            }

            slot->dsp->process(
                slot->in_ptrs.data(),
                slot->out_ptrs.data(),
                static_cast<int>(chunk));

            const double out_scale = slot->output_gain_linear;
            if (slot->out_channels == 1) {
                for (std::uint32_t i = 0; i < chunk; ++i) {
                    mono_samples[offset + i] = sanitize_nam_sample(slot->out_buffers[0][i] * out_scale);
                }
            } else {
                for (std::uint32_t i = 0; i < chunk; ++i) {
                    const double avg = 0.5 * (slot->out_buffers[0][i] + slot->out_buffers[1][i]);
                    mono_samples[offset + i] = sanitize_nam_sample(avg * out_scale);
                }
            }

            offset += chunk;
        }
    }

    // Smooth ~5 ms anti-click transition whenever a model is swapped or unloaded mid-stream.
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
