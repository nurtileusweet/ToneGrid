#include "ai_debugger.hpp"

#include <windows.h>
#include <winhttp.h>

#include <cmath>
#include <cstdio>
#include <sstream>
#include <vector>

namespace tonegrid::ui {

namespace {

std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 32);
    for (char c : in) {
        switch (c) {
        case '\"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) >= 0x20) {
                out.push_back(c);
            }
            break;
        }
    }
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// Extracts the first "text" or "content" JSON string value from a standard Gemini/OpenAI response.
std::string extract_llm_reply_text(const std::string& raw_body) {
    for (const char* key : {"\"text\":", "\"content\":"}) {
        const std::size_t pos = raw_body.find(key);
        if (pos == std::string::npos) continue;
        std::size_t q0 = raw_body.find('\"', pos + std::strlen(key));
        if (q0 == std::string::npos) continue;
        ++q0;
        std::string unescaped;
        for (std::size_t i = q0; i < raw_body.size(); ++i) {
            const char c = raw_body[i];
            if (c == '\\' && i + 1 < raw_body.size()) {
                const char nxt = raw_body[++i];
                if (nxt == 'n') unescaped.push_back('\n');
                else if (nxt == 't') unescaped.push_back('\t');
                else if (nxt == 'r') {}
                else unescaped.push_back(nxt);
            } else if (c == '\"') {
                return unescaped;
            } else {
                unescaped.push_back(c);
            }
        }
    }
    return raw_body;
}

bool call_llm_winhttp(
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& api_key,
    const std::string& prompt,
    std::string& out_reply,
    std::string& out_error) {
    out_reply.clear();
    out_error.clear();

    const bool is_gemini = (endpoint_url.find("generativelanguage.googleapis.com") != std::string::npos);
    std::string full_url = endpoint_url;
    if (is_gemini && full_url.find("key=") == std::string::npos) {
        full_url += (full_url.find('?') == std::string::npos ? "?key=" : "&key=") + api_key;
    }

    const std::wstring wurl = utf8_to_wide(full_url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        out_error = "Invalid LLM endpoint URL.";
        return false;
    }

    std::string payload;
    if (is_gemini) {
        payload = "{\"contents\":[{\"parts\":[{\"text\":\"" + json_escape(prompt) + "\"}]}]}";
    } else {
        payload = "{\"model\":\"" + json_escape(model_name) +
                  "\",\"messages\":[{\"role\":\"system\",\"content\":\"You are a guitar pedal analog electronics engineer.\"},"
                  "{\"role\":\"user\",\"content\":\"" + json_escape(prompt) + "\"}]}";
    }

    HINTERNET hSession = WinHttpOpen(
        L"ToneGrid-AI-Debugger/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        out_error = "WinHttpOpen failed.";
        return false;
    }

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        out_error = "WinHttpConnect failed (check network connectivity).";
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = "WinHttpOpenRequest failed.";
        return false;
    }

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!is_gemini) {
        headers += L"Authorization: Bearer " + utf8_to_wide(api_key) + L"\r\n";
    }

    const BOOL sent = WinHttpSendRequest(
        hRequest,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        payload.data(),
        static_cast<DWORD>(payload.size()),
        static_cast<DWORD>(payload.size()),
        0);

    if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = "HTTP request failed (offline or endpoint unreachable).";
        return false;
    }

    DWORD status_code = 0;
    DWORD status_sz = sizeof(status_code);
    WinHttpQueryHeaders(
        hRequest,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_sz,
        WINHTTP_NO_HEADER_INDEX);

    std::string response_body;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
        std::vector<char> buf(avail);
        DWORD read = 0;
        if (WinHttpReadData(hRequest, buf.data(), avail, &read) && read > 0) {
            response_body.append(buf.data(), read);
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (status_code < 200 || status_code >= 300) {
        out_error = "LLM API returned HTTP " + std::to_string(status_code) + ": " +
                    response_body.substr(0, 240);
        return false;
    }

    out_reply = extract_llm_reply_text(response_body);
    return !out_reply.empty();
}

} // namespace

AiCircuitDebugger::~AiCircuitDebugger() {
    if (worker_.joinable()) {
        worker_.join();
    }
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

    // Collect key component IDs by type for concrete advice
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

    const std::string prompt = build_llm_prompt(netlist, raw_json_netlist, spectrum);
    const std::string local_report = run_local_heuristic_analysis(netlist, spectrum);

    worker_ = std::thread([this, prompt, local_report, endpoint_url, model_name, api_key]() {
        AiDebugResult res{};
        res.prompt_text = prompt;
        res.ok = true;

        if (!api_key.empty() && !endpoint_url.empty()) {
            std::string llm_reply;
            std::string llm_err;
            if (call_llm_winhttp(endpoint_url, model_name, api_key, prompt, llm_reply, llm_err)) {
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

        {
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
