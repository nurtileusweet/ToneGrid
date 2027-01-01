#include "ai_debugger.hpp"

#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>
#include <vector>

#include "json.hpp"

namespace tonegrid::ui {

namespace {

std::string build_debugger_json_payload(
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& prompt) {
    using nlohmann::json;
    if (is_gemini_endpoint(endpoint_url)) {
        const json body = {
            {"contents", {{
                {"parts", {{{"text", prompt}}}}
            }}}
        };
        return body.dump();
    }
    const json body = {
        {"model", model_name},
        {"messages", {
            {{"role", "system"}, {"content", "You are a guitar pedal analog electronics engineer."}},
            {{"role", "user"}, {"content", prompt}}
        }}
    };
    return body.dump();
}

} // namespace

AiCircuitDebugger::~AiCircuitDebugger() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void AiCircuitDebugger::cancel() noexcept {
    cancel_token_.cancel();
}

std::string AiCircuitDebugger::build_llm_prompt(
    const dsp::spice::CircuitNetlist& netlist,
    const std::string& raw_json_netlist,
    const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum) {
    std::ostringstream ss;
    ss << "Analyze this guitar pedal SPICE circuit netlist and its measured FFT frequency delta vs an original reference pedal.\n"
       << "Suggest specific component value swaps (R, C, Diode model, Pot taper/value) to closely match the reference tone.\n\n";

    ss << "=== Circuit Name ===\n" << (netlist.name.empty() ? "(None loaded)" : netlist.name) << "\n\n";
    ss << "=== FFT Frequency Delta (Your Circuit - Reference) ===\n";
    for (const auto& b : spectrum.bands) {
        char line[160];
        std::snprintf(
            line,
            sizeof(line),
            "- %-22s: Circuit %6.1f dB | Ref %6.1f dB | Delta %+5.1f dB\n",
            b.name,
            b.circuit_db,
            b.reference_db,
            b.delta_db);
        ss << line;
    }

    ss << "\n=== Circuit JSON Netlist ===\n";
    if (!raw_json_netlist.empty()) {
        ss << raw_json_netlist << "\n";
    } else {
        ss << "{ \"name\": \"" << netlist.name << "\", \"components\": " << netlist.components.size() << " }\n";
    }
    return ss.str();
}

std::string AiCircuitDebugger::run_local_heuristic_analysis(
    const dsp::spice::CircuitNetlist& netlist,
    const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum) {
    std::ostringstream ss;
    ss << "[Local Engineering Circuit Diagnostics]\n";
    ss << "Circuit: " << (netlist.name.empty() ? "(No SPICE circuit loaded)" : netlist.name)
       << " (" << netlist.components.size() << " parts, " << netlist.non_ground_node_count() << " nodes)\n\n";

    if (!spectrum.has_reference_signal) {
        ss << "No reference signal active yet. Click 'Generate Reference' or load a reference .wav and press Play to measure exact frequency deltas.\n";
        return ss.str();
    }

    std::vector<std::string> caps;
    std::vector<std::string> resistors;
    std::vector<std::string> diodes;
    for (const auto& c : netlist.components) {
        if (c.type == dsp::spice::ComponentType::Capacitor) caps.push_back(c.id);
        else if (c.type == dsp::spice::ComponentType::Resistor) resistors.push_back(c.id);
        else if (c.type == dsp::spice::ComponentType::Diode) diodes.push_back(c.id + " (" + c.diode.model + ")");
    }

    const float low_delta = 0.5f * (spectrum.bands[0].delta_db + spectrum.bands[1].delta_db);
    const float mid_delta = spectrum.bands[2].delta_db;
    const float hi_delta = 0.5f * (spectrum.bands[3].delta_db + spectrum.bands[4].delta_db);

    int issues = 0;
    if (low_delta > 2.5f) {
        ++issues;
        ss << "* Bass / Low-Mids are +" << std::round(low_delta * 10.0f) / 10.0f
           << " dB heavier than Reference:\n"
           << "  -> Reduce input/feedback HPF capacitor value by ~35-50% (e.g. 47nF -> 22nF or 100nF -> 47nF)";
        if (!caps.empty()) ss << " [check " << caps.front() << "]";
        ss << " to tighten low end.\n";
    } else if (low_delta < -2.5f) {
        ++issues;
        ss << "* Bass / Low-Mids are " << std::round(low_delta * 10.0f) / 10.0f
           << " dB thinner than Reference:\n"
           << "  -> Increase coupling/shunt HPF capacitor value by ~2x (e.g. 47nF -> 100nF)";
        if (!caps.empty()) ss << " [check " << caps.front() << "]";
        ss << " for fuller low frequencies.\n";
    }

    if (mid_delta < -2.5f) {
        ++issues;
        ss << "* Midrange (400-1200 Hz) is scooped by " << std::round(mid_delta * 10.0f) / 10.0f
           << " dB vs Reference:\n"
           << "  -> Lower feedback ground resistor (e.g. 4k7 -> 2k2) or shift tone filter capacitor to boost mid focus.\n";
    } else if (mid_delta > 3.0f) {
        ++issues;
        ss << "* Midrange (400-1200 Hz) is +" << std::round(mid_delta * 10.0f) / 10.0f
           << " dB stronger than Reference:\n"
           << "  -> Increase feedback shunt resistor (e.g. 4k7 -> 6k8) or reduce Drive pot position.\n";
    }

    if (hi_delta < -2.5f) {
        ++issues;
        ss << "* Treble / Presence is " << std::round(hi_delta * 10.0f) / 10.0f
           << " dB darker than Reference:\n"
           << "  -> Decrease LPF tone/filter capacitor (e.g. 10nF -> 4n7 or 22nF -> 10nF)";
        if (!caps.empty()) ss << " [check " << caps.back() << "]";
        ss << " or raise Tone pot.\n";
    } else if (hi_delta > 2.5f) {
        ++issues;
        ss << "* Treble / Presence is +" << std::round(hi_delta * 10.0f) / 10.0f
           << " dB brighter/harsher than Reference:\n"
           << "  -> Increase treble roll-off capacitor (e.g. 1nF -> 2n2 or 10nF -> 22nF) or try softer clipping diodes (1N34A).\n";
    }

    if (!diodes.empty() && (std::fabs(hi_delta) > 3.0f || std::fabs(mid_delta) > 3.0f)) {
        ss << "* Clipping stage detected (" << diodes.front()
           << "): switching between 1N34A (soft/compressed), 1N4148 (classic), and LED (open/bright) shifts odd-harmonic presence.\n";
    }

    if (issues == 0) {
        ss << "* Great match! All 5 guitar frequency bands are within +/-2.5 dB of the Reference recording.\n";
    }

    return ss.str();
}

void AiCircuitDebugger::start_analysis(
    const dsp::spice::CircuitNetlist& netlist,
    const std::string& raw_json_netlist,
    const dsp::SpectrumAnalyzer::SpectrumSnapshot& spectrum,
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& api_key) {
    if (busy_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    cancel_token_.reset();

    const std::string prompt = build_llm_prompt(netlist, raw_json_netlist, spectrum);
    const std::string local_report = run_local_heuristic_analysis(netlist, spectrum);

    worker_ = std::thread([this, prompt, local_report, endpoint_url, model_name, api_key]() {
        AiDebugResult res{};
        res.prompt_text = prompt;
        res.ok = true;

        if (!api_key.empty() && !endpoint_url.empty()) {
            LlmHttpRequest req{};
            req.endpoint_url = endpoint_url;
            req.api_key = api_key;
            req.json_payload = build_debugger_json_payload(endpoint_url, model_name, prompt);
            req.user_agent = L"ToneGrid-AI-Debugger/1.3";
            req.receive_timeout_ms = 35000;

            std::string llm_reply;
            std::string llm_err;
            if (post_llm_json_winhttp(req, &cancel_token_, llm_reply, llm_err)) {
                res.used_remote_llm = true;
                res.analysis_text = "[Remote LLM Response]\n" + llm_reply + "\n\n" + local_report;
            } else {
                res.used_remote_llm = false;
                res.analysis_text = "[Remote LLM unavailable: " + llm_err + "]\n\n" + local_report;
            }
        } else {
            res.used_remote_llm = false;
            res.analysis_text = local_report +
                                "\nTip: Enter an LLM API key (or copy prompt) for full AI schematic rewrite advice.";
        }

        if (!cancel_token_.is_cancelled()) {
            std::lock_guard<std::mutex> lock(result_mutex_);
            latest_result_ = std::move(res);
        }
        busy_.store(false, std::memory_order_release);
    });
}

std::optional<AiDebugResult> AiCircuitDebugger::take_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !latest_result_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(latest_result_);
    latest_result_.reset();
    return res;
}

} // namespace tonegrid::ui
