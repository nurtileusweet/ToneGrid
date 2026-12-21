#pragma once

#include "tonegrid/dsp/spectrum_analyzer.hpp"

namespace tonegrid::ui {

// Renders a dual-trace logarithmic FFT magnitude analyzer (Your Circuit vs Original Reference)
// and a 5-band frequency difference table using ImDrawList.
void draw_fft_spectrum_overlay(
    const dsp::SpectrumAnalyzer::SpectrumSnapshot& snapshot,
    float height = 220.0f);

} // namespace tonegrid::ui
