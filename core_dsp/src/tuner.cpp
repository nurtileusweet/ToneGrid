#include "tonegrid/dsp/tuner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tonegrid::dsp {

namespace {

constexpr const char* kNoteNames[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

void format_midi_note_name(int midi_note, std::array<char, 8>& out_name) noexcept {
    const int pc = ((midi_note % 12) + 12) % 12;
    const int octave = (midi_note / 12) - 1;
    std::snprintf(out_name.data(), out_name.size(), "%s%d", kNoteNames[pc], octave);
}

} // namespace

ChromaticTuner::ChromaticTuner()
    : ring_(kBufferSize, 0.0f),
      window_buf_(kBufferSize, 0.0f),
      yin_buf_(kHalfSize, 0.0f) {
    reset();
}

void ChromaticTuner::reset() noexcept {
    std::fill(ring_.begin(), ring_.end(), 0.0f);
    write_index_.store(0, std::memory_order_relaxed);
    smoothed_freq_hz_ = 0.0f;
    has_lock_ = false;
}

void ChromaticTuner::push_samples(const float* mono_samples, std::uint32_t frame_count) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }
    std::uint32_t idx = write_index_.load(std::memory_order_relaxed);
    constexpr std::uint32_t kMask = static_cast<std::uint32_t>(kBufferSize - 1);
    for (std::uint32_t i = 0; i < frame_count; ++i) {
        ring_[idx & kMask] = mono_samples[i];
        ++idx;
    }
    write_index_.store(idx, std::memory_order_release);
}

TunerReading ChromaticTuner::analyze(double sample_rate) noexcept {
    TunerReading out{};
    const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;

    // Dynamic analysis window scaled to sample rate:
    // - <= 48 kHz: 2048 samples (~42 ms)
    // - <= 96 kHz: 4096 samples (~42 ms, handles 41.2 Hz E1 bass easily)
    // - > 96 kHz (e.g. 192 kHz): 8192 samples (~42 ms, handles 48 Hz+ / E2 82.4 Hz)
    std::size_t win_size = 2048;
    if (sr > 110000.0) {
        win_size = 8192;
    } else if (sr > 55000.0) {
        win_size = 4096;
    }
    const std::size_t half_size = win_size / 2;

    const std::uint32_t wp = write_index_.load(std::memory_order_acquire);
    constexpr std::size_t kMask = kBufferSize - 1;
    // Read the most recent win_size samples ending at wp
    const std::size_t start = static_cast<std::size_t>(wp - static_cast<std::uint32_t>(win_size)) & kMask;

    double sum_sq = 0.0;
    double mean = 0.0;
    for (std::size_t i = 0; i < win_size; ++i) {
        const float raw = ring_[(start + i) & kMask];
        const float s = std::isfinite(raw) ? raw : 0.0f;
        window_buf_[i] = s;
        mean += static_cast<double>(s);
    }
    const float dc = static_cast<float>(mean / static_cast<double>(win_size));
    for (std::size_t i = 0; i < win_size; ++i) {
        window_buf_[i] -= dc;
        sum_sq += static_cast<double>(window_buf_[i]) * static_cast<double>(window_buf_[i]);
    }

    const double rms = std::sqrt(sum_sq / static_cast<double>(win_size));
    // Require signal above -54 dBFS (~0.002 RMS) for stable tuning lock
    if (rms < 0.002) {
        has_lock_ = false;
        smoothed_freq_hz_ = 0.0f;
        return out;
    }

    // Guitar & 4/5-string Bass range: 38 Hz (D#1) .. 1250 Hz (D#6)
    const std::size_t min_tau = std::max<std::size_t>(8, static_cast<std::size_t>(sr / 1250.0));
    const std::size_t max_tau = std::min<std::size_t>(half_size - 2, static_cast<std::size_t>(sr / 38.0));
    if (min_tau >= max_tau) {
        return out;
    }

    // Step 1 & 2 of YIN: Difference function d(tau) and Cumulative Mean Normalized Difference d'(tau)
    yin_buf_[0] = 1.0f;
    double running_sum = 0.0;
    for (std::size_t tau = 1; tau <= max_tau + 1; ++tau) {
        double diff_sum = 0.0;
        for (std::size_t j = 0; j < half_size; ++j) {
            const double d = static_cast<double>(window_buf_[j]) - static_cast<double>(window_buf_[j + tau]);
            diff_sum += d * d;
        }
        running_sum += diff_sum;
        if (running_sum > 1.0e-12) {
            yin_buf_[tau] = static_cast<float>(diff_sum * static_cast<double>(tau) / running_sum);
        } else {
            yin_buf_[tau] = 1.0f;
        }
    }

    // Step 3: Absolute threshold search (first local minimum below 0.16, or global minimum if < 0.25)
    constexpr float kYinThresh = 0.16f;
    std::size_t best_tau = 0;
    float best_val = 1.0f;

    for (std::size_t tau = min_tau; tau <= max_tau; ++tau) {
        if (yin_buf_[tau] < kYinThresh) {
            while (tau + 1 <= max_tau && yin_buf_[tau + 1] < yin_buf_[tau]) {
                ++tau;
            }
            best_tau = tau;
            best_val = yin_buf_[tau];
            break;
        }
    }

    if (best_tau == 0) {
        for (std::size_t tau = min_tau; tau <= max_tau; ++tau) {
            if (yin_buf_[tau] < best_val) {
                best_val = yin_buf_[tau];
                best_tau = tau;
            }
        }
        if (best_val > 0.25f) {
            has_lock_ = false;
            return out;
        }
    }

    // Step 4: Parabolic interpolation around best_tau for sub-sample cent precision
    double refined_tau = static_cast<double>(best_tau);
    if (best_tau > 1 && best_tau + 1 <= max_tau) {
        const double y0 = static_cast<double>(yin_buf_[best_tau - 1]);
        const double y1 = static_cast<double>(yin_buf_[best_tau]);
        const double y2 = static_cast<double>(yin_buf_[best_tau + 1]);
        const double denom = 2.0 * (y0 - 2.0 * y1 + y2);
        if (std::fabs(denom) > 1.0e-12) {
            const double delta = std::clamp((y0 - y2) / denom, -0.5, 0.5);
            refined_tau += delta;
        }
    }

    const float raw_freq = static_cast<float>(sr / refined_tau);
    if (!(raw_freq >= 36.0f && raw_freq <= 1350.0f) || !std::isfinite(raw_freq)) {
        return out;
    }

    // Smooth needle jitter when tracking the same note, snap immediately on string/fret jump
    if (!has_lock_ || std::fabs(raw_freq - smoothed_freq_hz_) > smoothed_freq_hz_ * 0.04f) {
        smoothed_freq_hz_ = raw_freq;
    } else {
        smoothed_freq_hz_ += 0.35f * (raw_freq - smoothed_freq_hz_);
    }
    has_lock_ = true;

    const double midi_exact = 69.0 + 12.0 * std::log2(static_cast<double>(smoothed_freq_hz_) / 440.0);
    const int nearest_midi = static_cast<int>(std::llround(midi_exact));
    const float cents = static_cast<float>(std::clamp((midi_exact - static_cast<double>(nearest_midi)) * 100.0, -50.0, 50.0));

    out.valid = true;
    out.frequency_hz = smoothed_freq_hz_;
    out.cents = cents;
    out.midi_note = nearest_midi;
    format_midi_note_name(nearest_midi, out.note_name);
    out.confidence = std::clamp(1.0f - best_val, 0.0f, 1.0f);
    return out;
}

} // namespace tonegrid::dsp
