#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "llm_http_client.hpp"
#include "tonegrid/dsp/spectrum_analyzer.hpp"
#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::ui {

struct AiDebugResult {
    bool ok = false;
    bool used_remote_llm = false;
    std::string analysis_text;
    std::string prompt_text;
};

// AI Circuit Debugger (Step 5.4):
// Builds a structured engineering prompt from the JSON netlist + FFT frequency deltas,
// runs an instant offline heuristic circuit advisor, and optionally calls an LLM API
// asynchronously via WinHTTP on a background thread without blocking UI or audio.
class AiCircuitDebugger {
public:
    AiCircuitDebugger() = default;
    ~AiCircuitDebugger();

    AiCircuitDebugger(const AiCircuitDebugger&) = delete;
    AiCircuitDebugger& operator=(const AiCircuitDebugger&) = delete;

    // Builds the full structured prompt (JSON netlist + band-by-band FFT delta).
    [[nodiscard]] static std::string build_llm_prompt(
        const dsp::spice::CircuitNetlist& netlist,
        const std::string& raw_json_netlist,
        const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum);

    // Runs instant deterministic component-value tuning advice offline.
    [[nodiscard]] static std::string run_local_heuristic_analysis(
        const dsp::spice::CircuitNetlist& netlist,
        const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum);

    // Launches async analysis (if api_key is non-empty, sends prompt to LLM endpoint via WinHTTP;
    // otherwise returns local heuristic analysis immediately).
    void start_analysis(
        const dsp::spice::CircuitNetlist& netlist,
        const std::string& raw_json_netlist,
        const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum,
        const std::string& endpoint_url,
        const std::string& model_name,
        const std::string& api_key);

    void cancel() noexcept;
    [[nodiscard]] bool is_busy() const noexcept { return busy_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::optional<AiDebugResult> take_result();

private:
    std::atomic<bool> busy_{false};
    LlmHttpCancelToken cancel_token_{};
    std::mutex result_mutex_;
    std::optional<AiDebugResult> latest_result_;
    std::thread worker_;
};

} // namespace tonegrid::ui
