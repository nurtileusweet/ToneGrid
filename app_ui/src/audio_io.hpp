#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tonegrid::dsp {
struct DiClip;
class Engine;
}

namespace tonegrid::ui {

struct AudioDeviceInfo {
    std::string name;
    bool is_default = false;
};

struct AudioStreamStatus {
    bool running = false;
    bool playback_only = false;
    bool exclusive_mode = false;
    std::uint32_t sample_rate = 0;
    std::uint32_t capture_channels = 0;
    std::uint32_t playback_channels = 0;
    std::uint32_t buffer_frames = 0;
    std::uint64_t callback_count = 0;
    float cpu_load_percent = 0.0f;
    float peak_cpu_percent = 0.0f;
    std::uint32_t xrun_count = 0;
    float round_trip_latency_ms = 0.0f;
    std::string backend_name = "WASAPI";
    std::string last_error;
};

// Loads a .wav file from disk into a mono float32 DiClip in memory (UI / loader thread only).
bool load_wav_file_mono_f32(
    const std::wstring& file_path,
    std::unique_ptr<dsp::DiClip>& out_clip,
    std::string& out_error);

class AudioIO {
public:
    explicit AudioIO(dsp::Engine& dsp_engine);
    ~AudioIO();

    AudioIO(const AudioIO&) = delete;
    AudioIO& operator=(const AudioIO&) = delete;

    bool initialize();
    void shutdown();

    bool refresh_devices();

    [[nodiscard]] const std::vector<AudioDeviceInfo>& capture_devices() const noexcept;
    [[nodiscard]] const std::vector<AudioDeviceInfo>& playback_devices() const noexcept;

    [[nodiscard]] int default_capture_index() const noexcept;
    [[nodiscard]] int default_playback_index() const noexcept;

    bool start_duplex(
        int capture_index,
        int playback_index,
        std::uint32_t buffer_frames,
        bool exclusive_mode);
    void stop();
    void clear_telemetry() noexcept;

    [[nodiscard]] AudioStreamStatus status() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tonegrid::ui
