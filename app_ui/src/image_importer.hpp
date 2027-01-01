#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "llm_http_client.hpp"

namespace tonegrid::ui {

struct ImageImportResult {
    bool ok = false;
    std::string source_filename;
    std::string psim_json;
    std::string error;
    std::vector<std::string> warnings;
};

// Asynchronous Vision LLM schematic importer (Step 4.6):
// Reads a PNG/JPG/WebP schematic image, Base64-encodes it, sends it to Gemini or OpenAI-compatible
// Vision LLM API via WinHTTP on a background thread, extracts clean .psim JSON, and validates it.
class ImageSchematicImporter {
public:
    ImageSchematicImporter() = default;
    ~ImageSchematicImporter();

    ImageSchematicImporter(const ImageSchematicImporter&) = delete;
    ImageSchematicImporter& operator=(const ImageSchematicImporter&) = delete;

    [[nodiscard]] static std::string build_vision_prompt();
    [[nodiscard]] static std::string extract_json_object(const std::string& raw_text);

    void start_import(
        const std::filesystem::path& image_path,
        const std::string& endpoint_url,
        const std::string& model_name,
        const std::string& api_key);

    void cancel() noexcept;
    [[nodiscard]] bool is_busy() const noexcept { return busy_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::optional<ImageImportResult> take_result();

private:
    std::atomic<bool> busy_{false};
    LlmHttpCancelToken cancel_token_{};
    std::mutex result_mutex_;
    std::optional<ImageImportResult> latest_result_;
    std::thread worker_;
};

} // namespace tonegrid::ui
