#include "tonegrid/dsp/wav_recorder.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace tonegrid::dsp {

namespace {

void write_u16_le(std::ofstream& ofs, std::uint16_t v) {
    const char b[2] = {
        static_cast<char>(v & 0xFFU),
        static_cast<char>((v >> 8) & 0xFFU),
    };
    ofs.write(b, 2);
}

void write_u32_le(std::ofstream& ofs, std::uint32_t v) {
    const char b[4] = {
        static_cast<char>(v & 0xFFU),
        static_cast<char>((v >> 8) & 0xFFU),
        static_cast<char>((v >> 16) & 0xFFU),
        static_cast<char>((v >> 24) & 0xFFU),
    };
    ofs.write(b, 4);
}

void write_s24_le(std::ofstream& ofs, float sample) {
    const float clamped = std::clamp(std::isfinite(sample) ? sample : 0.0f, -1.0f, 1.0f);
    const auto iv = static_cast<std::int32_t>(std::llround(static_cast<double>(clamped) * 8388607.0));
    const auto uv = static_cast<std::uint32_t>(iv);
    const char b[3] = {
        static_cast<char>(uv & 0xFFU),
        static_cast<char>((uv >> 8) & 0xFFU),
        static_cast<char>((uv >> 16) & 0xFFU),
    };
    ofs.write(b, 3);
}

} // namespace

WavRecorder::WavRecorder()
    : ring_(kRingSize, 0.0f) {}

void WavRecorder::start_recording(double sample_rate) {
    recording_.store(false, std::memory_order_release);
    sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
    storage_.clear();
    storage_.reserve(static_cast<std::size_t>(sample_rate_ * 30.0)); // Pre-reserve 30s on UI thread
    // Align read_pos_ to current write_pos_ without resetting write_pos_ to avoid SPSC race
    const std::uint32_t current_wp = write_pos_.load(std::memory_order_acquire);
    read_pos_.store(current_wp, std::memory_order_release);
    dropped_samples_.store(0, std::memory_order_relaxed);
    recording_.store(true, std::memory_order_release);
}

void WavRecorder::stop_recording() {
    recording_.store(false, std::memory_order_release);
    drain_to_storage();
}

void WavRecorder::clear() {
    recording_.store(false, std::memory_order_release);
    const std::uint32_t current_wp = write_pos_.load(std::memory_order_acquire);
    read_pos_.store(current_wp, std::memory_order_release);
    dropped_samples_.store(0, std::memory_order_relaxed);
    storage_.clear();
}

void WavRecorder::push_samples_rt(const float* mono_samples, std::uint32_t frame_count) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }
    if (!recording_.load(std::memory_order_acquire)) {
        return;
    }

    constexpr std::uint32_t kMask = static_cast<std::uint32_t>(kRingSize - 1);
    std::uint32_t wp = write_pos_.load(std::memory_order_relaxed);
    const std::uint32_t rp = read_pos_.load(std::memory_order_acquire);
    const std::uint32_t used = wp - rp;
    const std::uint32_t avail = (used < kRingSize) ? (static_cast<std::uint32_t>(kRingSize) - used) : 0U;

    const std::uint32_t to_write = std::min(frame_count, avail);
    for (std::uint32_t i = 0; i < to_write; ++i) {
        ring_[wp & kMask] = mono_samples[i];
        ++wp;
    }
    write_pos_.store(wp, std::memory_order_release);

    if (to_write < frame_count) {
        dropped_samples_.fetch_add(frame_count - to_write, std::memory_order_relaxed);
    }
}

void WavRecorder::drain_to_storage() {
    constexpr std::uint32_t kMask = static_cast<std::uint32_t>(kRingSize - 1);
    const std::uint32_t wp = write_pos_.load(std::memory_order_acquire);
    std::uint32_t rp = read_pos_.load(std::memory_order_relaxed);
    const std::uint32_t avail = wp - rp;
    if (avail == 0) {
        return;
    }

    // Cap max continuous recording in RAM at 10 minutes at the active sample rate
    const double sr = (sample_rate_ > 0.0) ? sample_rate_ : 48000.0;
    const std::size_t max_storage_frames = static_cast<std::size_t>(sr * 600.0);
    const std::size_t room = (storage_.size() < max_storage_frames) ? (max_storage_frames - storage_.size()) : 0;
    const std::uint32_t to_read = static_cast<std::uint32_t>(std::min<std::size_t>(avail, room));

    const std::size_t old_sz = storage_.size();
    storage_.resize(old_sz + to_read);
    for (std::uint32_t i = 0; i < to_read; ++i) {
        storage_[old_sz + i] = ring_[rp & kMask];
        ++rp;
    }
    // Advance read_pos past any overflow if max recording length was reached
    if (to_read < avail) {
        rp = wp;
        recording_.store(false, std::memory_order_release);
    }
    read_pos_.store(rp, std::memory_order_release);
}

bool WavRecorder::save_wav_24bit(
    const std::filesystem::path& file_path,
    std::string& out_error,
    bool stereo_duplicate) const {
    out_error.clear();
    if (storage_.empty()) {
        out_error = "No recorded audio to export.";
        return false;
    }

    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        out_error = "Could not open output WAV file for writing.";
        return false;
    }

    const std::uint16_t channels = stereo_duplicate ? 2 : 1;
    const std::uint16_t bits_per_sample = 24;
    const std::uint16_t block_align = static_cast<std::uint16_t>(channels * (bits_per_sample / 8));
    const auto sr = static_cast<std::uint32_t>(std::llround(sample_rate_ > 0.0 ? sample_rate_ : 48000.0));
    const std::uint32_t byte_rate = sr * block_align;
    const std::uint64_t data_bytes_64 = static_cast<std::uint64_t>(storage_.size()) * block_align;
    if (data_bytes_64 > 0xFFFFFF00ULL) {
        out_error = "Recording exceeds 4 GB RIFF/WAVE limit.";
        return false;
    }
    const auto data_bytes = static_cast<std::uint32_t>(data_bytes_64);
    const std::uint32_t riff_size = 36U + data_bytes;

    // RIFF header
    ofs.write("RIFF", 4);
    write_u32_le(ofs, riff_size);
    ofs.write("WAVE", 4);

    // fmt chunk
    ofs.write("fmt ", 4);
    write_u32_le(ofs, 16U); // PCM chunk size
    write_u16_le(ofs, 1U);  // AudioFormat = 1 (PCM)
    write_u16_le(ofs, channels);
    write_u32_le(ofs, sr);
    write_u32_le(ofs, byte_rate);
    write_u16_le(ofs, block_align);
    write_u16_le(ofs, bits_per_sample);

    // data chunk
    ofs.write("data", 4);
    write_u32_le(ofs, data_bytes);
    for (float s : storage_) {
        write_s24_le(ofs, s);
        if (stereo_duplicate) {
            write_s24_le(ofs, s);
        }
    }

    if (!ofs.good()) {
        out_error = "Disk write error while exporting WAV file.";
        return false;
    }
    return true;
}

} // namespace tonegrid::dsp
