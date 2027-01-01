#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "tonegrid/dsp/di_player.hpp"
#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/dsp/ir_convolver.hpp"
#include "tonegrid/dsp/nam_processor.hpp"
#include "tonegrid/dsp/spice/spice_processor.hpp"

namespace tonegrid::ui {

struct DiLoadResult {
    std::uint64_t generation = 0;
    bool ok = false;
    std::string display_name;
    std::string error;
    std::unique_ptr<dsp::DiClip> clip;
};

struct NamLoadResult {
    std::uint64_t generation = 0;
    bool ok = false;
    std::string display_name;
    std::string error;
    dsp::NamProcessor::PreparedModel model;
};

struct IrLoadResult {
    std::uint64_t generation = 0;
    bool ok = false;
    std::string display_name;
    std::string error;
    dsp::IrConvolver::PreparedIr ir;
};

struct SpiceLoadResult {
    std::uint64_t generation = 0;
    std::size_t slot_index = 0;
    bool ok = false;
    bool keep_existing_layout = false;
    std::string display_name;
    std::string raw_json;
    std::string error;
    dsp::spice::SpiceProcessor::PreparedCircuit circuit;
};

struct RefWavLoadResult {
    std::uint64_t generation = 0;
    bool ok = false;
    std::string display_name;
    std::string error;
    std::unique_ptr<dsp::DiClip> clip;
};

// Runs heavy disk I/O, WAV decoding, NAM parsing/prewarming, and FFTConvolver init
// on a dedicated background thread so neither the UI thread nor the audio thread ever stalls.
class AssetLoader {
public:
    AssetLoader();
    ~AssetLoader();

    AssetLoader(const AssetLoader&) = delete;
    AssetLoader& operator=(const AssetLoader&) = delete;

    std::uint64_t request_di_wav(std::wstring file_path, std::string display_name);
    std::uint64_t request_ref_wav(std::wstring file_path, std::string display_name);
    std::uint64_t request_spice_circuit(
        std::wstring file_path,
        std::string display_name,
        double sample_rate,
        std::size_t slot_index = 0);
    std::uint64_t request_spice_json(
        std::string json_text,
        std::string display_name,
        double sample_rate,
        bool keep_existing_layout = true,
        std::size_t slot_index = 0);
    std::uint64_t request_nam_model(std::wstring file_path, std::string display_name, double sample_rate);
    std::uint64_t request_ir_wav(std::wstring file_path, std::string display_name, double sample_rate);

    void invalidate_spice_requests() noexcept;
    void invalidate_spice_slot(std::size_t slot_index) noexcept;
    void invalidate_nam_requests() noexcept;
    void invalidate_ir_requests() noexcept;

    [[nodiscard]] bool is_loading_di() const noexcept;
    [[nodiscard]] bool is_loading_ref() const noexcept;
    [[nodiscard]] bool is_loading_spice() const noexcept;
    [[nodiscard]] bool is_loading_nam() const noexcept;
    [[nodiscard]] bool is_loading_ir() const noexcept;

    // UI thread polling (fast, never blocks on disk I/O).
    [[nodiscard]] std::optional<DiLoadResult> take_di_result();
    [[nodiscard]] std::optional<RefWavLoadResult> take_ref_result();
    [[nodiscard]] std::optional<SpiceLoadResult> take_spice_result();
    [[nodiscard]] std::optional<NamLoadResult> take_nam_result();
    [[nodiscard]] std::optional<IrLoadResult> take_ir_result();

private:
    enum class JobKind : std::uint8_t {
        DiWav,
        RefWav,
        SpiceCircuit,
        SpiceJson,
        NamModel,
        IrWav,
    };

    struct Job {
        JobKind kind = JobKind::DiWav;
        std::uint64_t generation = 0;
        std::size_t slot_index = 0;
        std::wstring file_path;
        std::string inline_json;
        std::string display_name;
        double sample_rate = 48000.0;
        bool keep_existing_layout = false;
    };

    void worker_loop();

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<Job> job_queue_;
    bool stop_requested_ = false;

    std::mutex result_mutex_;
    std::optional<DiLoadResult> completed_di_;
    std::optional<RefWavLoadResult> completed_ref_;
    std::deque<SpiceLoadResult> completed_spice_queue_;
    std::optional<NamLoadResult> completed_nam_;
    std::optional<IrLoadResult> completed_ir_;

    std::atomic<std::uint64_t> latest_di_gen_{0};
    std::atomic<std::uint64_t> latest_ref_gen_{0};
    std::array<std::atomic<std::uint64_t>, dsp::Engine::kMaxSpiceSlots> latest_spice_slot_gen_{};
    std::atomic<std::uint64_t> latest_nam_gen_{0};
    std::atomic<std::uint64_t> latest_ir_gen_{0};

    std::atomic<std::uint32_t> pending_di_count_{0};
    std::atomic<std::uint32_t> pending_ref_count_{0};
    std::atomic<std::uint32_t> pending_spice_count_{0};
    std::atomic<std::uint32_t> pending_nam_count_{0};
    std::atomic<std::uint32_t> pending_ir_count_{0};

    std::thread worker_;
};

} // namespace tonegrid::ui
