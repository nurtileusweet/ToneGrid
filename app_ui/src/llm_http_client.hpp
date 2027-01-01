#pragma once

#include <atomic>
#include <mutex>
#include <string>

namespace tonegrid::ui {

// Thread-safe cancellation token that aborts an in-flight synchronous WinHTTP request
// immediately (so closing the application never hangs the UI thread waiting 30-60s on join()).
class LlmHttpCancelToken {
public:
    LlmHttpCancelToken() = default;
    ~LlmHttpCancelToken() { cancel(); }

    LlmHttpCancelToken(const LlmHttpCancelToken&) = delete;
    LlmHttpCancelToken& operator=(const LlmHttpCancelToken&) = delete;

    void reset() noexcept;
    void cancel() noexcept;
    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancelled_.load(std::memory_order_acquire);
    }

    // Internal hooks used by post_llm_json_winhttp.
    bool attach_request_handle(void* h_request) noexcept;
    void close_attached_request_handle() noexcept;

private:
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_;
    void* active_request_ = nullptr;
};

struct LlmHttpRequest {
    std::string endpoint_url;
    std::string api_key;
    std::string json_payload;
    std::wstring user_agent = L"ToneGrid-Studio/1.3";
    int receive_timeout_ms = 45000;
};

// Executes an HTTPS/HTTP POST to a Gemini or OpenAI-compatible endpoint:
// - Passes Gemini keys securely via `x-goog-api-key` header (never in URL query string).
// - Enforces WinHttpSetTimeouts and instant cancellation via LlmHttpCancelToken.
// - Parses the JSON envelope with nlohmann::json (full Unicode & nested object safety).
[[nodiscard]] bool post_llm_json_winhttp(
    const LlmHttpRequest& req,
    LlmHttpCancelToken* cancel_token,
    std::string& out_reply_text,
    std::string& out_error);

[[nodiscard]] bool is_gemini_endpoint(const std::string& endpoint_url) noexcept;

} // namespace tonegrid::ui
