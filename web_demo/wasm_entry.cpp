#include <cstdint>
#include <string>

#include "tonegrid/dsp/spice/spice_processor.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define TG_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define TG_EXPORT extern "C"
#endif

namespace {
tonegrid::dsp::spice::SpiceProcessor g_spice;
double g_sample_rate = 48000.0;
} // namespace

TG_EXPORT void tg_init(double sample_rate) {
    g_sample_rate = (sample_rate > 0.0) ? sample_rate : 48000.0;
    g_spice.prepare(g_sample_rate);
}

TG_EXPORT int tg_load_circuit_json(const char* json_str) {
    if (!json_str) return 0;
    std::string err;
    return g_spice.load_from_json(json_str, err) ? 1 : 0;
}

TG_EXPORT void tg_set_pot(int index, float pos) {
    if (index >= 0) {
        g_spice.set_pot_position(static_cast<std::size_t>(index), pos);
    }
}

TG_EXPORT void tg_set_battery(float volts, float sag_ohms) {
    g_spice.set_battery_sag(volts, sag_ohms);
}

TG_EXPORT void tg_process_block(float* samples, int frame_count) {
    if (!samples || frame_count <= 0) return;
    g_spice.process_mono_in_place(samples, static_cast<std::uint32_t>(frame_count), g_sample_rate);
}
