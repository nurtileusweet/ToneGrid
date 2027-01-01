#include "llm_http_client.hpp"

#include <windows.h>
#include <winhttp.h>

#include <exception>
#include <vector>

#include "json.hpp"

namespace tonegrid::ui {

namespace {

std::wstring utf8_to_wide_http(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool extract_llm_text_from_envelope(
    const std::string& response_body,
    bool is_gemini,
    std::string& out_text,
    std::string& out_error) {
    using nlohmann::json;
    out_text.clear();

    try {
        const json resp = json::parse(response_body);

        if (resp.is_object() && resp.contains("error")) {
            const auto& err_obj = resp["error"];
            if (err_obj.is_object() && err_obj.contains("message") && err_obj["message"].is_string()) {
                out_error = "LLM API error: " + err_obj["message"].get<std::string>();
                return false;
            }
        }

        if (is_gemini || resp.contains("candidates")) {
            if (resp.contains("candidates") && resp["candidates"].is_array() && !resp["candidates"].empty()) {
                const auto& cand = resp["candidates"][0];
                if (cand.is_object() && cand.contains("content") && cand["content"].is_object()) {
                    const auto& content = cand["content"];
                    if (content.contains("parts") && content["parts"].is_array()) {
                        for (const auto& part : content["parts"]) {
                            if (!part.is_object()) continue;
                            if (part.value("thought", false)) continue;
                            if (part.contains("text") && part["text"].is_string()) {
                                if (!out_text.empty()) out_text.push_back('\n');
                                out_text += part["text"].get<std::string>();
                            }
                        }
                        if (!out_text.empty()) {
                            return true;
                        }
                    }
                }
            }
        }

        if (resp.contains("choices") && resp["choices"].is_array() && !resp["choices"].empty()) {
            const auto& choice = resp["choices"][0];
            if (choice.is_object() && choice.contains("message") && choice["message"].is_object()) {
                const auto& msg = choice["message"];
                if (msg.contains("content") && msg["content"].is_string()) {
                    out_text = msg["content"].get<std::string>();
                    return !out_text.empty();
                }
            }
            if (choice.is_object() && choice.contains("text") && choice["text"].is_string()) {
                out_text = choice["text"].get<std::string>();
                return !out_text.empty();
            }
        }
    } catch (const std::exception& e) {
        out_error = std::string("Failed to parse LLM JSON response: ") + e.what();
        return false;
    }

    out_error = "LLM response JSON contained no text output.";
    return false;
}

} // namespace

void LlmHttpCancelToken::reset() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_request_ != nullptr) {
        WinHttpCloseHandle(static_cast<HINTERNET>(active_request_));
        active_request_ = nullptr;
    }
    cancelled_.store(false, std::memory_order_release);
}

void LlmHttpCancelToken::cancel() noexcept {
    cancelled_.store(true, std::memory_order_release);
    void* handle_to_close = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle_to_close = active_request_;
        active_request_ = nullptr;
    }
    if (handle_to_close != nullptr) {
        WinHttpCloseHandle(static_cast<HINTERNET>(handle_to_close));
    }
}

bool LlmHttpCancelToken::attach_request_handle(void* h_request) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_.load(std::memory_order_acquire)) {
        if (h_request != nullptr) {
            WinHttpCloseHandle(static_cast<HINTERNET>(h_request));
        }
        return false;
    }
    active_request_ = h_request;
    return true;
}

void LlmHttpCancelToken::close_attached_request_handle() noexcept {
    void* handle_to_close = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle_to_close = active_request_;
        active_request_ = nullptr;
    }
    if (handle_to_close != nullptr) {
        WinHttpCloseHandle(static_cast<HINTERNET>(handle_to_close));
    }
}

bool is_gemini_endpoint(const std::string& endpoint_url) noexcept {
    return endpoint_url.find("generativelanguage.googleapis.com") != std::string::npos;
}

bool post_llm_json_winhttp(
    const LlmHttpRequest& req,
    LlmHttpCancelToken* cancel_token,
    std::string& out_reply_text,
    std::string& out_error) {
    out_reply_text.clear();
    out_error.clear();

    if (cancel_token != nullptr && cancel_token->is_cancelled()) {
        out_error = "Request cancelled.";
        return false;
    }

    const bool is_gemini = is_gemini_endpoint(req.endpoint_url);
    const std::wstring wurl = utf8_to_wide_http(req.endpoint_url);
    if (wurl.empty()) {
        out_error = "Endpoint URL is empty.";
        return false;
    }

    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        out_error = "Invalid LLM endpoint URL.";
        return false;
    }

    HINTERNET hSession = WinHttpOpen(
        req.user_agent.c_str(),
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        out_error = "WinHttpOpen failed.";
        return false;
    }

    const int recv_ms = (req.receive_timeout_ms > 1000) ? req.receive_timeout_ms : 45000;
    WinHttpSetTimeouts(hSession, 10000, 15000, 30000, recv_ms);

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

    auto close_request_safely = [&]() {
        if (cancel_token != nullptr) {
            cancel_token->close_attached_request_handle();
        } else if (hRequest != nullptr) {
            WinHttpCloseHandle(hRequest);
        }
        hRequest = nullptr;
    };

    if (cancel_token != nullptr && !cancel_token->attach_request_handle(hRequest)) {
        hRequest = nullptr;
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = "Request cancelled.";
        return false;
    }

    std::wstring headers = L"Content-Type: application/json\r\n";
    if (!req.api_key.empty()) {
        if (is_gemini) {
            headers += L"x-goog-api-key: " + utf8_to_wide_http(req.api_key) + L"\r\n";
        } else {
            headers += L"Authorization: Bearer " + utf8_to_wide_http(req.api_key) + L"\r\n";
        }
    }

    const BOOL sent = WinHttpSendRequest(
        hRequest,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(req.json_payload.data()),
        static_cast<DWORD>(req.json_payload.size()),
        static_cast<DWORD>(req.json_payload.size()),
        0);

    if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
        const bool was_cancelled = (cancel_token != nullptr && cancel_token->is_cancelled());
        close_request_safely();
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = was_cancelled ? "Request cancelled."
                                  : "HTTP request failed or timed out (offline or endpoint unreachable).";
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
        if (cancel_token != nullptr && cancel_token->is_cancelled()) {
            close_request_safely();
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            out_error = "Request cancelled.";
            return false;
        }
        std::vector<char> buf(avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, buf.data(), avail, &read) || read == 0) {
            break;
        }
        response_body.append(buf.data(), read);
    }

    close_request_safely();
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (status_code < 200 || status_code >= 300) {
        std::string api_err;
        std::string dummy_txt;
        if (extract_llm_text_from_envelope(response_body, is_gemini, dummy_txt, api_err) ||
            api_err.rfind("LLM API error:", 0) == 0) {
            out_error = "HTTP " + std::to_string(status_code) + " - " + api_err;
        } else {
            out_error = "LLM API returned HTTP " + std::to_string(status_code) + ": " +
                        response_body.substr(0, 240);
        }
        return false;
    }

    return extract_llm_text_from_envelope(response_body, is_gemini, out_reply_text, out_error);
}

} // namespace tonegrid::ui
