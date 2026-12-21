#include "image_importer.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <vector>

#include "json.hpp"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

namespace {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string base64_encode(const std::vector<unsigned char>& bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);

    std::size_t i = 0;
    while (i + 3 <= bytes.size()) {
        const unsigned int v = (static_cast<unsigned int>(bytes[i]) << 16) |
                               (static_cast<unsigned int>(bytes[i + 1]) << 8) |
                               static_cast<unsigned int>(bytes[i + 2]);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }

    const std::size_t rem = bytes.size() - i;
    if (rem == 1) {
        const unsigned int v = static_cast<unsigned int>(bytes[i]) << 16;
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const unsigned int v = (static_cast<unsigned int>(bytes[i]) << 16) |
                               (static_cast<unsigned int>(bytes[i + 1]) << 8);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::string infer_mime_type(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".webp") return "image/webp";
    return "image/png";
}

bool call_vision_llm_winhttp(
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& api_key,
    const std::string& prompt,
    const std::string& mime_type,
    const std::string& image_b64,
    std::string& out_reply_text,
    std::string& out_error) {
    using nlohmann::json;

    out_reply_text.clear();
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
        out_error = "Invalid Vision LLM endpoint URL.";
        return false;
    }

    json req_body;
    if (is_gemini) {
        req_body = {
            {"contents", {{
                {"parts", {
                    {{"text", prompt}},
                    {{"inline_data", {{"mime_type", mime_type}, {"data", image_b64}}}}
                }}
            }}},
            {"generationConfig", {
                {"responseMimeType", "application/json"},
                {"temperature", 0.1}
            }}
        };
    } else {
        const std::string data_uri = "data:" + mime_type + ";base64," + image_b64;
        req_body = {
            {"model", model_name},
            {"temperature", 0.1},
            {"messages", {
                {{"role", "system"}, {"content", "You are an analog guitar pedal schematic OCR and netlist extractor. Output strictly valid JSON only."}},
                {{"role", "user"}, {"content", {
                    {{"type", "text"}, {"text", prompt}},
                    {{"type", "image_url"}, {"image_url", {{"url", data_uri}}}}
                }}}
            }}
        };
    }

    const std::string payload = req_body.dump();

    HINTERNET hSession = WinHttpOpen(
        L"ToneGrid-Vision-Importer/2.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        out_error = "WinHttpOpen failed.";
        return false;
    }

    // Generous 60s timeout for vision model inference
    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 60000);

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
        const_cast<char*>(payload.data()),
        static_cast<DWORD>(payload.size()),
        static_cast<DWORD>(payload.size()),
        0);

    if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        out_error = "Vision API HTTP request failed (offline or endpoint unreachable).";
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
        out_error = "Vision API returned HTTP " + std::to_string(status_code) + ": " +
                    response_body.substr(0, 240);
        return false;
    }

    try {
        const json resp = json::parse(response_body);
        if (is_gemini && resp.contains("candidates") && resp["candidates"].is_array() && !resp["candidates"].empty()) {
            const auto& parts = resp["candidates"][0]["content"]["parts"];
            if (parts.is_array() && !parts.empty() && parts[0].contains("text")) {
                out_reply_text = parts[0]["text"].get<std::string>();
                return true;
            }
        }
        if (resp.contains("choices") && resp["choices"].is_array() && !resp["choices"].empty()) {
            const auto& msg = resp["choices"][0]["message"];
            if (msg.contains("content") && msg["content"].is_string()) {
                out_reply_text = msg["content"].get<std::string>();
                return true;
            }
        }
    } catch (const std::exception& e) {
        out_error = std::string("Failed to parse Vision API JSON envelope: ") + e.what();
        return false;
    }

    out_error = "Vision API response contained no text output.";
    return false;
}

} // namespace

ImageSchematicImporter::~ImageSchematicImporter() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::string ImageSchematicImporter::build_vision_prompt() {
    return
        "Extract the guitar pedal electronic schematic from this image into strictly valid ToneGrid .psim JSON (version 2).\n"
        "Return ONLY raw JSON (no markdown fences, no commentary) following this exact schema:\n"
        "{\n"
        "  \"format_version\": 2,\n"
        "  \"meta\": {\"name\": \"Pedal Name\", \"author\": \"AI Vision Import\", \"date\": \"2026-12-21\", \"supply_voltage\": 9.0, \"input_net\": \"in\", \"output_net\": \"out\"},\n"
        "  \"components\": [\n"
        "    {\"id\": \"R1\", \"type\": \"R\", \"label\": \"R1\", \"value\": \"10k\", \"footprint\": \"AXIAL\", \"pins\": {\"a\": \"in\", \"b\": \"n1\"}},\n"
        "    {\"id\": \"C1\", \"type\": \"C\", \"label\": \"C1\", \"value\": \"47nF\", \"footprint\": \"FILM\", \"pins\": {\"a\": \"n1\", \"b\": \"0\"}},\n"
        "    {\"id\": \"D1\", \"type\": \"Diode\", \"label\": \"D1\", \"value\": \"1N4148\", \"model\": \"1N4148\", \"pins\": {\"anode\": \"n1\", \"cathode\": \"0\"}},\n"
        "    {\"id\": \"U1\", \"type\": \"OpAmp\", \"label\": \"U1\", \"value\": \"TL072\", \"model\": \"TL072\", \"pins\": {\"in_pos\": \"n1\", \"in_neg\": \"n2\", \"out\": \"n3\"}},\n"
        "    {\"id\": \"Q1\", \"type\": \"BJT\", \"label\": \"Q1\", \"value\": \"2N5088\", \"model\": \"2N5088\", \"polarity\": \"NPN\", \"pins\": {\"c\": \"n_c\", \"b\": \"n_b\", \"e\": \"n_e\"}},\n"
        "    {\"id\": \"VR1\", \"type\": \"Pot\", \"label\": \"Volume\", \"value\": \"100k\", \"taper\": \"log\", \"position\": 0.5, \"pins\": {\"cw\": \"n3\", \"wiper\": \"out\", \"ccw\": \"0\"}}\n"
        "  ]\n"
        "}\n"
        "Rules:\n"
        "- Allowed component types: R, C, Pot, Diode, OpAmp, BJT, JFET.\n"
        "- Use \"0\" for ground, \"in\" for guitar input, \"out\" for pedal output, \"vcc\" for +9V rail.\n"
        "- Use engineering values like \"4.7k\", \"47nF\", \"100uF\", \"1M\", \"220pF\".\n"
        "- Supported IC models: TL072, JRC4558, NE5532, LM741, LM308, LM386.\n"
        "- Supported Diode models: 1N4148, LED, 1N34A. Supported JFET: J201, 2N5457.";
}

std::string ImageSchematicImporter::extract_json_object(const std::string& raw_text) {
    const std::size_t first = raw_text.find('{');
    const std::size_t last = raw_text.rfind('}');
    if (first != std::string::npos && last != std::string::npos && last > first) {
        return raw_text.substr(first, last - first + 1);
    }
    return raw_text;
}

void ImageSchematicImporter::start_import(
    const std::filesystem::path& image_path,
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& api_key) {
    if (busy_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    worker_ = std::thread([this, image_path, endpoint_url, model_name, api_key]() {
        ImageImportResult res{};
        res.source_filename = image_path.filename().string();

        if (api_key.empty() || endpoint_url.empty()) {
            res.ok = false;
            res.error = "Configure a Vision LLM Endpoint & API Key in AI Settings first.";
        } else {
            std::ifstream ifs(image_path, std::ios::in | std::ios::binary);
            if (!ifs.is_open()) {
                res.ok = false;
                res.error = "Could not open image file: " + res.source_filename;
            } else {
                std::vector<unsigned char> bytes(
                    (std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                if (bytes.empty()) {
                    res.ok = false;
                    res.error = "Selected image file is empty.";
                } else if (bytes.size() > 16 * 1024 * 1024) {
                    res.ok = false;
                    res.error = "Image file exceeds 16 MB limit.";
                } else {
                    const std::string b64 = base64_encode(bytes);
                    const std::string mime = infer_mime_type(image_path);
                    std::string reply_text;
                    std::string http_err;
                    if (!call_vision_llm_winhttp(
                            endpoint_url, model_name, api_key, build_vision_prompt(), mime, b64, reply_text, http_err)) {
                        res.ok = false;
                        res.error = http_err;
                    } else {
                        const std::string clean_json = extract_json_object(reply_text);
                        layout::PsimProject parsed;
                        std::string parse_err;
                        if (!layout::deserialize_psim_json(clean_json, parsed, parse_err, &res.warnings)) {
                            res.ok = false;
                            res.error = "AI returned invalid .psim JSON: " + parse_err;
                        } else {
                            res.ok = true;
                            res.psim_json = layout::serialize_psim_json(parsed);
                        }
                    }
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock(result_mutex_);
            latest_result_ = std::move(res);
        }
        busy_.store(false, std::memory_order_release);
    });
}

std::optional<ImageImportResult> ImageSchematicImporter::take_result() {
    std::unique_lock<std::mutex> lock(result_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !latest_result_.has_value()) {
        return std::nullopt;
    }
    auto res = std::move(latest_result_);
    latest_result_.reset();
    return res;
}

} // namespace tonegrid::ui
