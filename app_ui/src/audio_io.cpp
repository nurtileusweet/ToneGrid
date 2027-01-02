#include "audio_io.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

#include "tonegrid/dsp/di_player.hpp"
#include "tonegrid/dsp/engine.hpp"

#define MA_NO_FLAC
#define MA_NO_MP3
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4127 4201 4244 4245 4324 4456 4457 4458 4459 4505 4701 4703)
#endif
#include "miniaudio.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace tonegrid::ui {

bool load_wav_file_mono_f32(
    const std::wstring& file_path,
    std::unique_ptr<dsp::DiClip>& out_clip,
    std::string& out_error) {
    out_clip.reset();
    out_error.clear();

    if (file_path.empty()) {
        out_error = "File path is empty.";
        return false;
    }

    // Decode to mono float32 at the file's native sample rate.
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 0);
    ma_decoder decoder{};
    const ma_result init_res = ma_decoder_init_file_w(file_path.c_str(), &config, &decoder);
    if (init_res != MA_SUCCESS) {
        out_error = std::string("Failed to decode WAV file: ") + ma_result_description(init_res);
        return false;
    }

    auto clip = std::make_unique<dsp::DiClip>();
    clip->sample_rate = (decoder.outputSampleRate > 0) ? decoder.outputSampleRate : 48000;

    ma_uint64 length_frames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &length_frames) == MA_SUCCESS &&
        length_frames > 0 && length_frames < 50000000ULL) {
        clip->samples.reserve(static_cast<std::size_t>(length_frames));
    }

    constexpr ma_uint64 kChunkFrames = 4096;
    float chunk_buf[kChunkFrames];

    while (true) {
        ma_uint64 frames_read = 0;
        const ma_result read_res = ma_decoder_read_pcm_frames(
            &decoder, chunk_buf, kChunkFrames, &frames_read);
        if (frames_read > 0) {
            clip->samples.insert(
                clip->samples.end(),
                chunk_buf,
                chunk_buf + static_cast<std::size_t>(frames_read));
        }
        if (read_res == MA_AT_END || frames_read == 0) {
            break;
        }
        if (read_res != MA_SUCCESS) {
            ma_decoder_uninit(&decoder);
            out_error = std::string("Error while reading WAV frames: ") +
                        ma_result_description(read_res);
            return false;
        }
    }

    ma_decoder_uninit(&decoder);

    if (clip->samples.empty()) {
        out_error = "WAV file contains 0 audio frames.";
        return false;
    }

    out_clip = std::move(clip);
    return true;
}

struct AudioIO::Impl {
    explicit Impl(dsp::Engine& engine) : dsp_engine(engine) {
        LARGE_INTEGER freq{};
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            inv_qpc_freq = 1.0 / static_cast<double>(freq.QuadPart);
        }
    }

    static void data_callback(
        ma_device* device,
        void* output,
        const void* input,
        ma_uint32 frame_count) {
        // Real-Time Audio Safety: NO heap allocations, NO locks, NO I/O here.
        auto* self = static_cast<Impl*>(device->pUserData);
        if (self == nullptr) {
            return;
        }

        LARGE_INTEGER t0{};
        QueryPerformanceCounter(&t0);

        const std::uint32_t in_channels = (input != nullptr) ? device->capture.channels : 0;
        auto* out_f = static_cast<float*>(output);
        self->dsp_engine.process_duplex(
            static_cast<const float*>(input),
            in_channels,
            out_f,
            device->playback.channels,
            frame_count);

        // Transparent DAC safety soft-clipper (1:1 up to 0.90, smooth saturation to +/-0.995)
        // prevents harsh digital WASAPI clipping in speakers/headphones.
        if (out_f != nullptr && device->playback.channels > 0) {
            const std::size_t total = static_cast<std::size_t>(frame_count) * device->playback.channels;
            constexpr float kKnee = 0.90f;
            constexpr float kHeadroom = 0.095f;
            for (std::size_t i = 0; i < total; ++i) {
                const float x = out_f[i];
                const float ax = std::fabs(x);
                if (ax > kKnee) {
                    out_f[i] = std::copysign(kKnee + kHeadroom * std::tanh((ax - kKnee) / kHeadroom), x);
                }
            }
        }

        LARGE_INTEGER t1{};
        QueryPerformanceCounter(&t1);
        if (self->inv_qpc_freq > 0.0 && frame_count > 0 && device->sampleRate > 0) {
            const double elapsed_sec =
                static_cast<double>(t1.QuadPart - t0.QuadPart) * self->inv_qpc_freq;
            const double budget_sec =
                static_cast<double>(frame_count) / static_cast<double>(device->sampleRate);
            const float inst_pct =
                static_cast<float>(std::clamp((elapsed_sec / budget_sec) * 100.0, 0.0, 999.0));

            const float prev_avg = self->cpu_load_pct.load(std::memory_order_relaxed);
            const float next_avg = (prev_avg <= 0.0f) ? inst_pct : (prev_avg * 0.90f + inst_pct * 0.10f);
            self->cpu_load_pct.store(next_avg, std::memory_order_relaxed);

            const float prev_peak = self->peak_cpu_pct.load(std::memory_order_relaxed);
            if (inst_pct > prev_peak) {
                self->peak_cpu_pct.store(inst_pct, std::memory_order_relaxed);
            }
            if (elapsed_sec > budget_sec) {
                self->xrun_count.fetch_add(1, std::memory_order_relaxed);
            }
        }

        self->callback_count.fetch_add(1, std::memory_order_relaxed);
        self->actual_buffer_frames.store(frame_count, std::memory_order_relaxed);
    }

    dsp::Engine& dsp_engine;

    ma_context context{};
    bool context_initialized = false;

    ma_device device{};
    bool device_initialized = false;
    bool stream_running = false;
    bool playback_only = false;
    bool exclusive_mode = false;

    std::uint32_t sample_rate = 0;
    std::uint32_t capture_channels = 0;
    std::uint32_t playback_channels = 0;

    std::vector<AudioDeviceInfo> capture_list;
    std::vector<ma_device_id> capture_ids;
    std::vector<AudioDeviceInfo> playback_list;
    std::vector<ma_device_id> playback_ids;

    int default_capture_idx = -1;
    int default_playback_idx = -1;

    double inv_qpc_freq = 0.0;
    std::atomic<std::uint64_t> callback_count{0};
    std::atomic<std::uint32_t> actual_buffer_frames{0};
    std::atomic<float> cpu_load_pct{0.0f};
    std::atomic<float> peak_cpu_pct{0.0f};
    std::atomic<std::uint32_t> xrun_count{0};

    std::string last_error;
};

AudioIO::AudioIO(dsp::Engine& dsp_engine)
    : impl_(std::make_unique<Impl>(dsp_engine)) {}

AudioIO::~AudioIO() {
    shutdown();
}

bool AudioIO::initialize() {
    if (impl_->context_initialized) {
        return true;
    }

    const ma_backend backends[] = {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm};
    const ma_context_config ctx_config = ma_context_config_init();
    const ma_result res = ma_context_init(backends, 3, &ctx_config, &impl_->context);
    if (res != MA_SUCCESS) {
        impl_->last_error = std::string("Failed to initialize Windows audio context: ") +
                            ma_result_description(res);
        return false;
    }

    impl_->context_initialized = true;
    impl_->last_error.clear();
    return refresh_devices();
}

void AudioIO::shutdown() {
    stop();
    if (impl_->context_initialized) {
        ma_context_uninit(&impl_->context);
        impl_->context_initialized = false;
    }
}

bool AudioIO::refresh_devices() {
    if (!impl_->context_initialized) {
        impl_->last_error = "Audio context is not initialized.";
        return false;
    }

    ma_device_info* playback_infos = nullptr;
    ma_uint32 playback_count = 0;
    ma_device_info* capture_infos = nullptr;
    ma_uint32 capture_count = 0;

    const ma_result res = ma_context_get_devices(
        &impl_->context,
        &playback_infos,
        &playback_count,
        &capture_infos,
        &capture_count);
    if (res != MA_SUCCESS) {
        impl_->last_error = std::string("Failed to enumerate WASAPI devices: ") +
                            ma_result_description(res);
        return false;
    }

    impl_->capture_list.clear();
    impl_->capture_ids.clear();
    impl_->default_capture_idx = -1;
    for (ma_uint32 i = 0; i < capture_count; ++i) {
        const bool is_def = (capture_infos[i].isDefault != 0);
        if (is_def && impl_->default_capture_idx < 0) {
            impl_->default_capture_idx = static_cast<int>(i);
        }
        impl_->capture_list.push_back(AudioDeviceInfo{
            .name = capture_infos[i].name,
            .is_default = is_def,
        });
        impl_->capture_ids.push_back(capture_infos[i].id);
    }
    if (impl_->default_capture_idx < 0 && !impl_->capture_list.empty()) {
        impl_->default_capture_idx = 0;
    }

    impl_->playback_list.clear();
    impl_->playback_ids.clear();
    impl_->default_playback_idx = -1;
    for (ma_uint32 i = 0; i < playback_count; ++i) {
        const bool is_def = (playback_infos[i].isDefault != 0);
        if (is_def && impl_->default_playback_idx < 0) {
            impl_->default_playback_idx = static_cast<int>(i);
        }
        impl_->playback_list.push_back(AudioDeviceInfo{
            .name = playback_infos[i].name,
            .is_default = is_def,
        });
        impl_->playback_ids.push_back(playback_infos[i].id);
    }
    if (impl_->default_playback_idx < 0 && !impl_->playback_list.empty()) {
        impl_->default_playback_idx = 0;
    }

    impl_->last_error.clear();
    return true;
}

const std::vector<AudioDeviceInfo>& AudioIO::capture_devices() const noexcept {
    return impl_->capture_list;
}

const std::vector<AudioDeviceInfo>& AudioIO::playback_devices() const noexcept {
    return impl_->playback_list;
}

int AudioIO::default_capture_index() const noexcept {
    return impl_->default_capture_idx;
}

int AudioIO::default_playback_index() const noexcept {
    return impl_->default_playback_idx;
}

bool AudioIO::start_duplex(
    int capture_index,
    int playback_index,
    std::uint32_t buffer_frames,
    bool exclusive_mode) {
    stop();

    if (!impl_->context_initialized) {
        impl_->last_error = "Audio context is not initialized.";
        return false;
    }
    if (impl_->playback_ids.empty()) {
        impl_->last_error = "No WASAPI playback (output) device found.";
        return false;
    }
    if (playback_index < 0 || std::cmp_greater_equal(playback_index, impl_->playback_ids.size())) {
        playback_index = impl_->default_playback_idx;
    }

    const bool has_capture = !impl_->capture_ids.empty();
    if (has_capture &&
        (capture_index < 0 || std::cmp_greater_equal(capture_index, impl_->capture_ids.size()))) {
        capture_index = impl_->default_capture_idx;
    }

    const ma_device_type dev_type = has_capture ? ma_device_type_duplex : ma_device_type_playback;
    ma_device_config config = ma_device_config_init(dev_type);

    if (has_capture) {
        config.capture.pDeviceID = &impl_->capture_ids[static_cast<std::size_t>(capture_index)];
        config.capture.format = ma_format_f32;
        config.capture.channels = 0; // Native capture channel count
        config.capture.shareMode = exclusive_mode ? ma_share_mode_exclusive : ma_share_mode_shared;
    }

    config.playback.pDeviceID = &impl_->playback_ids[static_cast<std::size_t>(playback_index)];
    config.playback.format = ma_format_f32;
    config.playback.channels = 2; // Stereo playback
    config.playback.shareMode = exclusive_mode ? ma_share_mode_exclusive : ma_share_mode_shared;

    config.sampleRate = 0; // Native device sample rate
    config.periodSizeInFrames = buffer_frames;
    config.periods = 2;
    config.performanceProfile = ma_performance_profile_low_latency;
    config.wasapi.noAutoConvertSRC = MA_FALSE;
    config.dataCallback = &Impl::data_callback;
    config.pUserData = impl_.get();

    ma_result res = ma_device_init(&impl_->context, &config, &impl_->device);
    if (res != MA_SUCCESS && exclusive_mode) {
        // Gracefully fall back to shared mode if the driver rejects WASAPI Exclusive mode.
        exclusive_mode = false;
        if (has_capture) config.capture.shareMode = ma_share_mode_shared;
        config.playback.shareMode = ma_share_mode_shared;
        res = ma_device_init(&impl_->context, &config, &impl_->device);
    }
    if (res != MA_SUCCESS) {
        impl_->last_error = std::string("Failed to open audio device: ") +
                            ma_result_description(res);
        return false;
    }
    impl_->device_initialized = true;

    const std::uint32_t actual_sr = impl_->device.sampleRate;
    const std::uint32_t actual_period = impl_->device.playback.internalPeriodSizeInFrames > 0
                                            ? impl_->device.playback.internalPeriodSizeInFrames
                                            : buffer_frames;

    impl_->dsp_engine.prepare(dsp::EngineConfig{
        .sample_rate = static_cast<double>(actual_sr),
        .max_block_size = actual_period,
    });
    impl_->callback_count.store(0, std::memory_order_relaxed);
    impl_->actual_buffer_frames.store(actual_period, std::memory_order_relaxed);
    impl_->cpu_load_pct.store(0.0f, std::memory_order_relaxed);
    impl_->peak_cpu_pct.store(0.0f, std::memory_order_relaxed);
    impl_->xrun_count.store(0, std::memory_order_relaxed);

    res = ma_device_start(&impl_->device);
    if (res != MA_SUCCESS) {
        impl_->last_error = std::string("Failed to start WASAPI stream: ") +
                            ma_result_description(res);
        ma_device_uninit(&impl_->device);
        impl_->device_initialized = false;
        return false;
    }

    impl_->stream_running = true;
    impl_->playback_only = !has_capture;
    impl_->exclusive_mode = exclusive_mode;
    impl_->sample_rate = actual_sr;
    impl_->capture_channels = has_capture ? impl_->device.capture.channels : 0;
    impl_->playback_channels = impl_->device.playback.channels;
    impl_->last_error.clear();
    return true;
}

void AudioIO::stop() {
    if (impl_->device_initialized) {
        ma_device_uninit(&impl_->device);
        impl_->device_initialized = false;
    }
    impl_->stream_running = false;
    impl_->playback_only = false;
    impl_->sample_rate = 0;
    impl_->capture_channels = 0;
    impl_->playback_channels = 0;
    impl_->callback_count.store(0, std::memory_order_relaxed);
    impl_->actual_buffer_frames.store(0, std::memory_order_relaxed);
    impl_->cpu_load_pct.store(0.0f, std::memory_order_relaxed);
    impl_->peak_cpu_pct.store(0.0f, std::memory_order_relaxed);
    impl_->xrun_count.store(0, std::memory_order_relaxed);
    impl_->dsp_engine.di_player().reclaim_all_stopped();
    for (std::size_t s = 0; s < dsp::Engine::kMaxSpiceSlots; ++s) {
        impl_->dsp_engine.spice_slot(s).reclaim_all_stopped();
    }
    impl_->dsp_engine.nam_processor().reclaim_all_stopped();
    impl_->dsp_engine.ir_convolver().reclaim_all_stopped();
}

void AudioIO::clear_telemetry() noexcept {
    impl_->peak_cpu_pct.store(0.0f, std::memory_order_relaxed);
    impl_->xrun_count.store(0, std::memory_order_relaxed);
}

AudioStreamStatus AudioIO::status() const {
    const std::uint32_t frames = impl_->actual_buffer_frames.load(std::memory_order_relaxed);
    float rt_latency_ms = 0.0f;
    if (impl_->stream_running && impl_->sample_rate > 0 && frames > 0) {
        // Duplex capture + playback double-buffered period estimate (+ ~1.5 ms WASAPI shared mixer overhead)
        const float one_way_ms = (static_cast<float>(frames) * 1000.0f) / static_cast<float>(impl_->sample_rate);
        rt_latency_ms = (impl_->playback_only ? one_way_ms : (2.0f * one_way_ms)) +
                        (impl_->exclusive_mode ? 0.3f : 2.0f);
    }
    const char* backend_str = impl_->context_initialized
                                  ? ma_get_backend_name(impl_->context.backend)
                                  : "WASAPI";
    return AudioStreamStatus{
        .running = impl_->stream_running,
        .playback_only = impl_->playback_only,
        .exclusive_mode = impl_->exclusive_mode,
        .sample_rate = impl_->sample_rate,
        .capture_channels = impl_->capture_channels,
        .playback_channels = impl_->playback_channels,
        .buffer_frames = frames,
        .callback_count = impl_->callback_count.load(std::memory_order_relaxed),
        .cpu_load_percent = impl_->cpu_load_pct.load(std::memory_order_relaxed),
        .peak_cpu_percent = impl_->peak_cpu_pct.load(std::memory_order_relaxed),
        .xrun_count = impl_->xrun_count.load(std::memory_order_relaxed),
        .round_trip_latency_ms = rt_latency_ms,
        .backend_name = (backend_str != nullptr) ? backend_str : "WASAPI",
        .last_error = impl_->last_error,
    };
}

} // namespace tonegrid::ui
