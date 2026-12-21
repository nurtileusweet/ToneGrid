#include "tonegrid/dsp/di_library.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace tonegrid::dsp {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

// Karplus-Strong plucked string burst mixed into an output buffer for realistic guitar/bass DI harmonics.
void synthesize_plucked_note(
    std::vector<float>& out,
    std::uint32_t sample_rate,
    double start_sec,
    double duration_sec,
    double freq_hz,
    float amplitude,
    float brightness, // 0.0 (warm/dark) .. 1.0 (bright single-coil)
    float damping,    // 0.990 (palm mute) .. 0.9992 (ringing)
    std::mt19937& rng) {
    if (freq_hz <= 20.0 || sample_rate == 0) {
        return;
    }
    const auto start_idx = static_cast<std::size_t>(std::max(0.0, start_sec * sample_rate));
    const auto num_samples = static_cast<std::size_t>(std::max(0.0, duration_sec * sample_rate));
    if (start_idx >= out.size() || num_samples == 0) {
        return;
    }

    const std::size_t delay_len = std::max<std::size_t>(
        2, static_cast<std::size_t>(std::llround(static_cast<double>(sample_rate) / freq_hz)));
    std::vector<float> ring(delay_len, 0.0f);

    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    // Shape pick transient noise according to pickup brightness
    float lp = 0.0f;
    const float pick_alpha = 0.18f + 0.72f * std::clamp(brightness, 0.0f, 1.0f);
    for (std::size_t i = 0; i < delay_len; ++i) {
        const float n = noise(rng);
        lp += pick_alpha * (n - lp);
        // Add subtle fundamental seed for rich body
        const float body = 0.35f * static_cast<float>(std::sin(kTwoPi * static_cast<double>(i) / static_cast<double>(delay_len)));
        ring[i] = (lp + body) * amplitude;
    }

    std::size_t pos = 0;
    const float lp_mix = 0.25f + 0.50f * (1.0f - std::clamp(brightness, 0.0f, 1.0f));
    const std::size_t end_idx = std::min(out.size(), start_idx + num_samples);

    for (std::size_t i = start_idx; i < end_idx; ++i) {
        const std::size_t next_pos = (pos + 1) % delay_len;
        const float cur = ring[pos];
        const float nxt = ring[next_pos];
        const float filtered = damping * (cur * (1.0f - lp_mix) + nxt * lp_mix);
        ring[pos] = filtered;
        pos = next_pos;

        // Smooth fade-out at end of note to prevent clicks
        float env = 1.0f;
        const std::size_t rem = end_idx - i;
        if (rem < 240) {
            env = static_cast<float>(rem) / 240.0f;
        }
        out[i] += cur * env;
    }
}

} // namespace

const std::vector<BuiltinDiInfo>& builtin_di_presets() {
    static const std::vector<BuiltinDiInfo> kPresets = {
        {BuiltinDiPreset::SingleCoilClean, "Single-Coil (E Std)", "Bright Strat-style arpeggio & chord DI"},
        {BuiltinDiPreset::HumbuckerCrunch, "Humbucker (E Std)", "Warm Les Paul mid-heavy rock chord DI"},
        {BuiltinDiPreset::DropDRiff, "Drop-D Riff (Metal)", "Tight palm-muted Drop-D power chord riff"},
        {BuiltinDiPreset::BassGroove, "Bass Guitar (E1 Std)", "Deep P-Bass fingerstyle groove DI"},
    };
    return kPresets;
}

float normalize_clip_rms(
    DiClip& clip,
    float target_rms_dbfs,
    float peak_ceiling_dbfs) noexcept {
    if (clip.samples.empty()) {
        return 1.0f;
    }

    double sum_sq = 0.0;
    float peak = 0.0f;
    for (float s : clip.samples) {
        if (!std::isfinite(s)) continue;
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
        peak = std::max(peak, std::fabs(s));
    }

    const float rms = std::sqrt(static_cast<float>(sum_sq / static_cast<double>(clip.samples.size())));
    if (rms < 1.0e-7f || peak < 1.0e-7f) {
        return 1.0f;
    }

    const float target_rms = std::pow(10.0f, target_rms_dbfs * 0.05f);
    const float peak_ceiling = std::pow(10.0f, peak_ceiling_dbfs * 0.05f);

    float gain = target_rms / rms;
    if (peak * gain > peak_ceiling) {
        gain = peak_ceiling / peak;
    }

    for (float& s : clip.samples) {
        s = std::isfinite(s) ? (s * gain) : 0.0f;
    }
    return gain;
}

std::unique_ptr<DiClip> generate_builtin_di_clip(
    BuiltinDiPreset preset,
    std::uint32_t sample_rate) {
    if (sample_rate == 0) sample_rate = 48000;
    auto clip = std::make_unique<DiClip>();
    clip->sample_rate = sample_rate;
    constexpr double kLoopSec = 4.0;
    clip->samples.assign(static_cast<std::size_t>(kLoopSec * sample_rate), 0.0f);

    std::mt19937 rng(static_cast<std::uint32_t>(preset) * 7919U + 1337U);

    switch (preset) {
    case BuiltinDiPreset::SingleCoilClean: {
        // Bright Em9 / Cmaj7 arpeggiated progression
        const double notes[] = {164.81, 246.94, 293.66, 369.99, 130.81, 196.00, 246.94, 329.63};
        for (int i = 0; i < 8; ++i) {
            synthesize_plucked_note(
                clip->samples, sample_rate, i * 0.48, 1.1, notes[i], 0.55f, 0.88f, 0.9985f, rng);
        }
        break;
    }
    case BuiltinDiPreset::HumbuckerCrunch: {
        // Warm A5 -> G5 -> D5 -> E5 rock power chords
        struct Chord { double t; double f1; double f2; double f3; };
        const Chord chords[] = {
            {0.00, 110.00, 164.81, 220.00},
            {1.00, 98.00, 146.83, 196.00},
            {2.00, 146.83, 220.00, 293.66},
            {3.00, 164.81, 246.94, 329.63},
        };
        for (const auto& ch : chords) {
            synthesize_plucked_note(clip->samples, sample_rate, ch.t, 0.95, ch.f1, 0.50f, 0.45f, 0.9982f, rng);
            synthesize_plucked_note(clip->samples, sample_rate, ch.t + 0.012, 0.93, ch.f2, 0.45f, 0.42f, 0.9980f, rng);
            synthesize_plucked_note(clip->samples, sample_rate, ch.t + 0.024, 0.91, ch.f3, 0.38f, 0.40f, 0.9978f, rng);
        }
        break;
    }
    case BuiltinDiPreset::DropDRiff: {
        // Tight palm-muted Drop-D (73.42 Hz) chugs + open power chords
        const double times[] = {0.0, 0.25, 0.50, 0.75, 1.0, 1.5, 2.0, 2.25, 2.50, 2.75, 3.0, 3.5};
        const bool open[] = {false, false, true, false, false, true, false, false, true, false, true, true};
        const double roots[] = {73.42, 73.42, 87.31, 73.42, 73.42, 98.00, 73.42, 73.42, 82.41, 73.42, 110.0, 98.00};
        for (int i = 0; i < 12; ++i) {
            const float damp = open[i] ? 0.9978f : 0.9915f;
            const double dur = open[i] ? 0.48 : 0.22;
            synthesize_plucked_note(clip->samples, sample_rate, times[i], dur, roots[i], 0.65f, 0.55f, damp, rng);
            synthesize_plucked_note(clip->samples, sample_rate, times[i] + 0.006, dur, roots[i] * 1.498, 0.55f, 0.52f, damp, rng);
        }
        break;
    }
    case BuiltinDiPreset::BassGroove: {
        // Deep E1 -> G1 -> A1 -> B1 bassline
        const double notes[] = {41.20, 41.20, 49.00, 55.00, 61.74, 55.00, 49.00, 41.20};
        for (int i = 0; i < 8; ++i) {
            synthesize_plucked_note(
                clip->samples, sample_rate, i * 0.50, 0.47, notes[i], 0.75f, 0.25f, 0.9988f, rng);
        }
        break;
    }
    }

    // Apply brief fade at loop boundaries so looping is 100% click-free.
    const std::size_t fade = std::min<std::size_t>(128, clip->samples.size() / 4);
    for (std::size_t i = 0; i < fade; ++i) {
        const float g = static_cast<float>(i) / static_cast<float>(fade);
        clip->samples[i] *= g;
        clip->samples[clip->samples.size() - 1 - i] *= g;
    }

    normalize_clip_rms(*clip, -18.0f, -1.0f);
    return clip;
}

std::unique_ptr<DiClip> generate_reference_pedal_clip(
    const DiClip& dry_di,
    std::string_view pedal_style) {
    auto ref = std::make_unique<DiClip>();
    ref->sample_rate = (dry_di.sample_rate > 0) ? dry_di.sample_rate : 48000;
    ref->samples.resize(dry_di.samples.size(), 0.0f);

    const double sr = static_cast<double>(ref->sample_rate);
    const bool is_ts = (pedal_style.find("Tube") != std::string_view::npos ||
                        pedal_style.find("TS") != std::string_view::npos);
    const bool is_boost = (pedal_style.find("Boost") != std::string_view::npos ||
                           pedal_style.find("LPB") != std::string_view::npos);

    // Calibrated analytical reference pedal model (HPF mid-focus -> soft/hard saturation -> LPF tone)
    const double hp_fc = is_ts ? 720.0 : (is_boost ? 60.0 : 120.0);
    const double lp_fc = is_ts ? 3800.0 : (is_boost ? 8500.0 : 4500.0);
    const double drive = is_ts ? 18.0 : (is_boost ? 3.5 : 14.0);
    const double hp_a = std::exp(-kTwoPi * hp_fc / sr);
    const double lp_a = std::exp(-kTwoPi * lp_fc / sr);

    double hp_state = 0.0;
    double lp_state = 0.0;

    for (std::size_t i = 0; i < dry_di.samples.size(); ++i) {
        const double x = static_cast<double>(dry_di.samples[i]);
        hp_state = hp_a * hp_state + (1.0 - hp_a) * x;
        const double hp_out = x - hp_state;

        double y = 0.0;
        if (is_ts) {
            // Classic TS808 soft clipping + clean blend
            y = 0.65 * std::tanh(drive * hp_out) + 0.35 * x;
        } else if (is_boost) {
            // Warm transistor boost saturation
            y = 0.85 * std::tanh(drive * hp_out);
        } else {
            // Hard silicon diode clipper
            y = 0.60 * std::tanh(drive * hp_out);
        }

        lp_state = lp_a * lp_state + (1.0 - lp_a) * y;
        ref->samples[i] = static_cast<float>(lp_state);
    }

    normalize_clip_rms(*ref, -16.0f, -1.0f);
    return ref;
}

} // namespace tonegrid::dsp
