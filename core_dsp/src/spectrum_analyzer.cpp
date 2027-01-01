#include "tonegrid/dsp/spectrum_analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <complex>

namespace tonegrid::dsp {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr float kMinDb = -90.0f;

// In-place iterative radix-2 Cooley-Tukey FFT on pre-allocated fixed array using precomputed bit-reversal.
void fft_radix2_preallocated(
    std::array<std::complex<double>, SpectrumAnalyzer::kFftSize>& buf,
    const std::array<std::uint16_t, SpectrumAnalyzer::kFftSize>& bit_rev) noexcept {
    constexpr std::size_t n = SpectrumAnalyzer::kFftSize;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = bit_rev[i];
        if (i < j) {
            std::swap(buf[i], buf[j]);
        }
    }

    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -kTwoPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t j = 0; j < len / 2; ++j) {
                const auto u = buf[i + j];
                const auto v = buf[i + j + len / 2] * w;
                buf[i + j] = u + v;
                buf[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

void compute_log_magnitude_db(
    const std::array<float, SpectrumAnalyzer::kFftSize>& ring,
    std::uint32_t write_pos,
    double sample_rate,
    const std::array<double, SpectrumAnalyzer::kFftSize>& hann_window,
    const std::array<std::uint16_t, SpectrumAnalyzer::kFftSize>& bit_rev,
    std::array<std::complex<double>, SpectrumAnalyzer::kFftSize>& fft_buf,
    const std::array<float, SpectrumAnalyzer::kNumLogBins>& freqs_hz,
    std::array<float, SpectrumAnalyzer::kNumLogBins>& out_db,
    float& out_total_energy) noexcept {
    constexpr std::size_t N = SpectrumAnalyzer::kFftSize;

    double energy = 0.0;
    const std::size_t start = static_cast<std::size_t>(write_pos) & (N - 1);
    for (std::size_t i = 0; i < N; ++i) {
        const float raw = ring[(start + i) & (N - 1)];
        const double s = std::isfinite(raw) ? static_cast<double>(raw) : 0.0;
        energy += s * s;
        fft_buf[i] = std::complex<double>(s * hann_window[i], 0.0);
    }
    out_total_energy = static_cast<float>(energy / static_cast<double>(N));

    fft_radix2_preallocated(fft_buf, bit_rev);

    const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
    const double bin_hz = sr / static_cast<double>(N);
    const double norm = 2.0 / (static_cast<double>(N) * 0.5); // Compensate Hann coherent gain

    for (std::size_t b = 0; b < SpectrumAnalyzer::kNumLogBins; ++b) {
        const double f_center = static_cast<double>(freqs_hz[b]);
        const double f_lo = (b == 0) ? (f_center * 0.92) : std::sqrt(static_cast<double>(freqs_hz[b - 1]) * f_center);
        const double f_hi = (b + 1 == SpectrumAnalyzer::kNumLogBins)
                                ? (f_center * 1.08)
                                : std::sqrt(f_center * static_cast<double>(freqs_hz[b + 1]));

        const std::size_t k0 = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::floor(f_lo / bin_hz)), 1, N / 2 - 1);
        const std::size_t k1 = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::ceil(f_hi / bin_hz)), k0, N / 2 - 1);

        double sum_mag_sq = 0.0;
        std::size_t count = 0;
        for (std::size_t k = k0; k <= k1; ++k) {
            const double mag = std::abs(fft_buf[k]) * norm;
            sum_mag_sq += mag * mag;
            ++count;
        }
        const double rms_mag = (count > 0) ? std::sqrt(sum_mag_sq / static_cast<double>(count)) : 0.0;
        const float db = (rms_mag > 1.0e-6)
                             ? static_cast<float>(20.0 * std::log10(rms_mag))
                             : kMinDb;
        out_db[b] = std::clamp(db, kMinDb, 6.0f);
    }
}

} // namespace

SpectrumAnalyzer::SpectrumAnalyzer() {
    for (std::size_t i = 0; i < kFftSize; ++i) {
        hann_window_[i] =
            0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kFftSize - 1)));
    }
    bit_rev_[0] = 0;
    for (std::size_t i = 1, j = 0; i < kFftSize; ++i) {
        std::size_t bit = kFftSize >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        bit_rev_[i] = static_cast<std::uint16_t>(j);
    }
    constexpr double kFMin = 40.0;
    constexpr double kFMax = 12000.0;
    const double ratio = std::pow(kFMax / kFMin, 1.0 / static_cast<double>(kNumLogBins - 1));
    for (std::size_t i = 0; i < kNumLogBins; ++i) {
        cached_freqs_hz_[i] = static_cast<float>(kFMin * std::pow(ratio, static_cast<double>(i)));
    }
    reset();
}

void SpectrumAnalyzer::reset() noexcept {
    circuit_ring_.fill(0.0f);
    reference_ring_.fill(0.0f);
    write_index_.store(0, std::memory_order_relaxed);
    smoothed_circuit_db_.fill(kMinDb);
    smoothed_reference_db_.fill(kMinDb);
    initialized_smoothing_ = false;
}

void SpectrumAnalyzer::push_samples(
    const float* circuit_samples,
    const float* reference_samples,
    std::uint32_t frame_count) noexcept {
    if (frame_count == 0) {
        return;
    }

    std::uint32_t idx = write_index_.load(std::memory_order_relaxed);
    constexpr std::uint32_t kMask = static_cast<std::uint32_t>(kFftSize - 1);
    for (std::uint32_t i = 0; i < frame_count; ++i) {
        const std::uint32_t slot = idx & kMask;
        circuit_ring_[slot] = (circuit_samples != nullptr) ? circuit_samples[i] : 0.0f;
        reference_ring_[slot] = (reference_samples != nullptr) ? reference_samples[i] : 0.0f;
        ++idx;
    }
    write_index_.store(idx, std::memory_order_release);
}

void SpectrumAnalyzer::compute_snapshot(double sample_rate, SpectrumSnapshot& out_snapshot) {
    out_snapshot.freqs_hz = cached_freqs_hz_;

    const std::uint32_t wp = write_index_.load(std::memory_order_acquire);

    std::array<float, kNumLogBins> raw_circuit{};
    std::array<float, kNumLogBins> raw_ref{};
    float circuit_energy = 0.0f;
    float ref_energy = 0.0f;

    compute_log_magnitude_db(
        circuit_ring_, wp, sample_rate, hann_window_, bit_rev_, fft_workspace_,
        out_snapshot.freqs_hz, raw_circuit, circuit_energy);
    compute_log_magnitude_db(
        reference_ring_, wp, sample_rate, hann_window_, bit_rev_, fft_workspace_,
        out_snapshot.freqs_hz, raw_ref, ref_energy);
    (void)circuit_energy;

    out_snapshot.has_reference_signal = (ref_energy > 1.0e-8f);

    constexpr float kSmooth = 0.35f;
    for (std::size_t i = 0; i < kNumLogBins; ++i) {
        if (!initialized_smoothing_) {
            smoothed_circuit_db_[i] = raw_circuit[i];
            smoothed_reference_db_[i] = raw_ref[i];
        } else {
            smoothed_circuit_db_[i] += kSmooth * (raw_circuit[i] - smoothed_circuit_db_[i]);
            smoothed_reference_db_[i] += kSmooth * (raw_ref[i] - smoothed_reference_db_[i]);
        }
        out_snapshot.circuit_db[i] = smoothed_circuit_db_[i];
        out_snapshot.reference_db[i] = smoothed_reference_db_[i];
    }
    initialized_smoothing_ = true;

    struct BandSpec { const char* name; float lo; float hi; };
    constexpr std::array<BandSpec, kNumSummaryBands> kBands = {{
        {"Low (60-150 Hz)", 60.0f, 150.0f},
        {"Low-Mid (150-400 Hz)", 150.0f, 400.0f},
        {"Mid (400-1.2 kHz)", 400.0f, 1200.0f},
        {"High-Mid (1.2-3.5 kHz)", 1200.0f, 3500.0f},
        {"Treble (3.5-8 kHz)", 3500.0f, 8000.0f},
    }};

    for (std::size_t b = 0; b < kNumSummaryBands; ++b) {
        double sum_pow_c = 0.0;
        double sum_pow_r = 0.0;
        int cnt = 0;
        for (std::size_t i = 0; i < kNumLogBins; ++i) {
            if (out_snapshot.freqs_hz[i] >= kBands[b].lo &&
                out_snapshot.freqs_hz[i] <= kBands[b].hi) {
                sum_pow_c += std::pow(10.0, static_cast<double>(out_snapshot.circuit_db[i]) * 0.1);
                sum_pow_r += std::pow(10.0, static_cast<double>(out_snapshot.reference_db[i]) * 0.1);
                ++cnt;
            }
        }
        const float avg_c = (cnt > 0 && sum_pow_c > 0.0)
                                ? std::clamp(static_cast<float>(10.0 * std::log10(sum_pow_c / cnt)), kMinDb, 6.0f)
                                : kMinDb;
        const float avg_r = (cnt > 0 && sum_pow_r > 0.0)
                                ? std::clamp(static_cast<float>(10.0 * std::log10(sum_pow_r / cnt)), kMinDb, 6.0f)
                                : kMinDb;
        out_snapshot.bands[b] = BandDelta{
            .name = kBands[b].name,
            .min_hz = kBands[b].lo,
            .max_hz = kBands[b].hi,
            .circuit_db = avg_c,
            .reference_db = avg_r,
            .delta_db = avg_c - avg_r,
        };
    }
}

} // namespace tonegrid::dsp
