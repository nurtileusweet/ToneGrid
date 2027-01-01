#include "image_importer.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

#include "json.hpp"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

namespace {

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

std::string build_vision_json_payload(
    const std::string& endpoint_url,
    const std::string& model_name,
    const std::string& prompt,
    const std::string& mime_type,
    const std::string& image_b64) {
    using nlohmann::json;
    if (is_gemini_endpoint(endpoint_url)) {
        const json req_body = {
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
        return req_body.dump();
    }
    const std::string data_uri = "data:" + mime_type + ";base64," + image_b64;
    const json req_body = {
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
    return req_body.dump();
}

} // namespace

ImageSchematicImporter::~ImageSchematicImporter() {
    cancel();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ImageSchematicImporter::cancel() noexcept {
    cancel_token_.cancel();
}

std::string ImageSchematicImporter::build_vision_prompt() {
    return
        "Extract the guitar pedal electronic schematic from this image into strictly valid ToneGrid .psim JSON (version 2).\n"
        "Return ONLY raw JSON (no markdown fences, no commentary) following this exact schema:\n"
        "{\n"
        "  \"format_version\": 2,\n"
        "  \"meta\": {\"name\": \"Pedal Name\", \"author\": \"AI Vision Import\", \"date\": \"2027-01-01\", \"supply_voltage\": 9.0, \"input_net\": \"in\", \"output_net\": \"out\"},\n"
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
        "- Allowed component types: R, C, Pot, Diode, OpAmp, BJT, JFET, Triode.\n"
        "- Use \"0\" for ground, \"in\" for guitar input, \"out\" for pedal output, \"vcc\" for +9V rail.\n"
        "- Use engineering values like \"4.7k\", \"47nF\", \"100uF\", \"1M\", \"220pF\".\n"
        "- Supported IC models: TL072, JRC4558, NE5532, LM741, LM308, LM386.\n"
        "- Supported Diode models: 1N4148, LED, 1N34A. Supported JFET: J201, 2N5457. Supported Triode: 12AX7, 12AU7.";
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
    cancel_token_.reset();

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
                    LlmHttpRequest req{};
                    req.endpoint_url = endpoint_url;
                    req.api_key = api_key;
                    req.json_payload =
                        build_vision_json_payload(endpoint_url, model_name, build_vision_prompt(), mime, b64);
                    req.user_agent = L"ToneGrid-Vision-Importer/1.3";
                    req.receive_timeout_ms = 60000;

                    std::string reply_text;
                    std::string http_err;
                    if (!post_llm_json_winhttp(req, &cancel_token_, reply_text, http_err)) {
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

        if (!cancel_token_.is_cancelled()) {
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
