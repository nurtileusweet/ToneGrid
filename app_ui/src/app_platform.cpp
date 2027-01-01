#include "app_platform.hpp"

#include <windows.h>
#include <objbase.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <knownfolders.h>
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4091)
#endif
#include <dbghelp.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <cwchar>
#include <exception>
#include <fstream>
#include <mutex>
#include <vector>

#include "json.hpp"
#include "tonegrid_version.hpp"

namespace tonegrid::ui {

namespace {

std::mutex g_log_mutex;
std::filesystem::path g_log_file_path;
std::filesystem::path g_crash_dir_path;

std::string wide_to_utf8_plat(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string base64_encode_bytes(const unsigned char* data, std::size_t len) {
    static constexpr char kTbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= len) {
        const unsigned int v = (static_cast<unsigned int>(data[i]) << 16) |
                               (static_cast<unsigned int>(data[i + 1]) << 8) |
                               static_cast<unsigned int>(data[i + 2]);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back(kTbl[(v >> 6) & 0x3F]);
        out.push_back(kTbl[v & 0x3F]);
        i += 3;
    }
    const std::size_t rem = len - i;
    if (rem == 1) {
        const unsigned int v = static_cast<unsigned int>(data[i]) << 16;
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const unsigned int v = (static_cast<unsigned int>(data[i]) << 16) |
                               (static_cast<unsigned int>(data[i + 1]) << 8);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back(kTbl[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::vector<unsigned char> base64_decode_bytes(std::string_view in) {
    auto val_of = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<unsigned char> out;
    out.reserve((in.size() * 3) / 4);
    unsigned int buf = 0;
    int bits = 0;
    for (char ch : in) {
        if (ch == '=') break;
        const int v = val_of(static_cast<unsigned char>(ch));
        if (v < 0) continue;
        buf = (buf << 6) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((buf >> bits) & 0xFFU));
        }
    }
    return out;
}

// Encrypts an UTF-8 secret with the current Windows user's DPAPI master key.
std::string dpapi_encrypt_to_b64(const std::string& plain) {
    if (plain.empty()) return {};
    DATA_BLOB in_blob{};
    in_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()));
    in_blob.cbData = static_cast<DWORD>(plain.size());
    DATA_BLOB out_blob{};
    if (!CryptProtectData(&in_blob, L"ToneGridApiKey", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string b64 = base64_encode_bytes(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return b64;
}

std::string dpapi_decrypt_from_b64(std::string_view b64) {
    if (b64.empty()) return {};
    std::vector<unsigned char> raw = base64_decode_bytes(b64);
    if (raw.empty()) return {};
    DATA_BLOB in_blob{};
    in_blob.pbData = raw.data();
    in_blob.cbData = static_cast<DWORD>(raw.size());
    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(&in_blob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string plain(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return plain;
}

std::filesystem::path query_known_folder(REFKNOWNFOLDERID rfid, const wchar_t* fallback_env) {
    PWSTR raw_path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(rfid, KF_FLAG_CREATE, nullptr, &raw_path)) && raw_path != nullptr) {
        std::filesystem::path p(raw_path);
        CoTaskMemFree(raw_path);
        return p / L"ToneGrid";
    }
    if (raw_path != nullptr) {
        CoTaskMemFree(raw_path);
    }
    wchar_t buf[MAX_PATH] = {};
    if (GetEnvironmentVariableW(fallback_env, buf, MAX_PATH) > 0) {
        return std::filesystem::path(buf) / L"ToneGrid";
    }
    return std::filesystem::current_path() / L"ToneGrid_UserData";
}

void write_log_line(const char* level, std::string_view msg) noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        if (g_log_file_path.empty()) return;

        SYSTEMTIME st{};
        GetLocalTime(&st);
        char prefix[64];
        std::snprintf(
            prefix, sizeof(prefix),
            "%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] ",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            level);

        std::ofstream ofs(g_log_file_path, std::ios::app | std::ios::binary);
        if (ofs.is_open()) {
            ofs << prefix << msg << "\n";
        }
    } catch (...) {
    }
}

#define TG_WIDE_IMPL(x) L##x
#define TG_WIDE(x) TG_WIDE_IMPL(x)

LONG WINAPI tonegrid_unhandled_exception_filter(EXCEPTION_POINTERS* ex_ptrs) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t dump_name[128];
    std::swprintf(
        dump_name, 128,
        L"ToneGrid_v" TG_WIDE(TONEGRID_VERSION_STRING) L"_crash_%04u%02u%02u_%02u%02u%02u.dmp",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    const std::filesystem::path dump_path = g_crash_dir_path / dump_name;

    if (HMODULE dbg = LoadLibraryW(L"dbghelp.dll")) {
        using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
            HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
            PMINIDUMP_EXCEPTION_INFORMATION,
            PMINIDUMP_USER_STREAM_INFORMATION,
            PMINIDUMP_CALLBACK_INFORMATION);
        if (auto fn = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbg, "MiniDumpWriteDump"))) {
            HANDLE hFile = CreateFileW(
                dump_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = ex_ptrs;
                mei.ClientPointers = FALSE;
                fn(GetCurrentProcess(), GetCurrentProcessId(), hFile, MiniDumpNormal,
                   (ex_ptrs != nullptr) ? &mei : nullptr, nullptr, nullptr);
                CloseHandle(hFile);
            }
        }
        FreeLibrary(dbg);
    }

    char err_buf[160];
    const DWORD code = (ex_ptrs && ex_ptrs->ExceptionRecord) ? ex_ptrs->ExceptionRecord->ExceptionCode : 0;
    std::snprintf(err_buf, sizeof(err_buf),
                  "Unhandled SEH exception 0x%08lX; minidump written.", static_cast<unsigned long>(code));
    write_log_line("FATAL", err_buf);
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

std::filesystem::path get_roaming_appdata_dir() {
    static const std::filesystem::path dir = []() {
        const auto p = query_known_folder(FOLDERID_RoamingAppData, L"APPDATA");
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }();
    return dir;
}

std::filesystem::path get_user_presets_dir() {
    const auto p = get_roaming_appdata_dir() / L"presets";
    std::error_code ec;
    std::filesystem::create_directories(p, ec);
    return p;
}

std::filesystem::path get_autosave_recovery_path() {
    return get_roaming_appdata_dir() / L"autosave_recovery.psim";
}

std::filesystem::path get_imgui_ini_path() {
    return get_roaming_appdata_dir() / L"imgui.ini";
}

std::filesystem::path get_local_logs_dir() {
    static const std::filesystem::path dir = []() {
        const auto p = query_known_folder(FOLDERID_LocalAppData, L"LOCALAPPDATA") / L"logs";
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }();
    return dir;
}

void init_logging_and_crash_handler() {
    g_crash_dir_path = get_local_logs_dir();
    g_log_file_path = g_crash_dir_path / L"tonegrid.log";

    // Rotate log file if > 2 MB
    std::error_code ec;
    if (std::filesystem::exists(g_log_file_path, ec) &&
        std::filesystem::file_size(g_log_file_path, ec) > 2 * 1024 * 1024) {
        std::filesystem::rename(g_log_file_path, g_crash_dir_path / L"tonegrid.prev.log", ec);
    }

    SetUnhandledExceptionFilter(&tonegrid_unhandled_exception_filter);
    log_info(std::string("ToneGrid Studio v") + TONEGRID_VERSION_STRING + " initialized.");
}

void log_info(std::string_view msg) noexcept { write_log_line("INFO", msg); }
void log_warn(std::string_view msg) noexcept { write_log_line("WARN", msg); }
void log_error(std::string_view msg) noexcept { write_log_line("ERROR", msg); }

bool load_app_settings(AppSettings& out_settings) {
    using nlohmann::json;
    const auto path = get_roaming_appdata_dir() / L"settings.json";
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    try {
        const json j = json::parse(ifs);
        if (!j.is_object()) return false;

        out_settings.capture_device_name = j.value("capture_device_name", out_settings.capture_device_name);
        out_settings.playback_device_name = j.value("playback_device_name", out_settings.playback_device_name);
        out_settings.input_channel_mode = std::clamp(j.value("input_channel_mode", 0), 0, 2);
        out_settings.buffer_size_index = std::clamp(j.value("buffer_size_index", 1), 0, 3);
        out_settings.exclusive_mode = j.value("exclusive_mode", false);
        out_settings.input_gain_db = std::clamp(j.value("input_gain_db", 0.0f), -24.0f, 24.0f);
        out_settings.output_gain_db = std::clamp(j.value("output_gain_db", 0.0f), -24.0f, 24.0f);
        out_settings.noise_gate_enabled = j.value("noise_gate_enabled", false);
        out_settings.noise_gate_threshold_db = std::clamp(j.value("noise_gate_threshold_db", -48.0f), -80.0f, -10.0f);

        out_settings.paper_mode = j.value("paper_mode", true);
        out_settings.stripboard_style = std::clamp(j.value("stripboard_style", 1), 1, 2);
        out_settings.default_author = j.value("default_author", out_settings.default_author);

        out_settings.window_x = j.value("window_x", -1);
        out_settings.window_y = j.value("window_y", -1);
        out_settings.window_w = std::clamp(j.value("window_w", 1440), 1024, 7680);
        out_settings.window_h = std::clamp(j.value("window_h", 900), 640, 4320);
        out_settings.window_maximized = j.value("window_maximized", false);

        out_settings.last_nam_path = j.value("last_nam_path", "");
        out_settings.last_ir_path = j.value("last_ir_path", "");
        out_settings.last_di_path = j.value("last_di_path", "");

        if (j.contains("recent_projects") && j["recent_projects"].is_array()) {
            out_settings.recent_projects.clear();
            for (const auto& item : j["recent_projects"]) {
                if (item.is_string() && out_settings.recent_projects.size() < 8) {
                    out_settings.recent_projects.push_back(item.get<std::string>());
                }
            }
        }

        out_settings.llm_endpoint = j.value("llm_endpoint", out_settings.llm_endpoint);
        out_settings.llm_model = j.value("llm_model", out_settings.llm_model);
        const std::string enc_key = j.value("llm_api_key_dpapi", "");
        if (!enc_key.empty()) {
            const std::string dec = dpapi_decrypt_from_b64(enc_key);
            if (!dec.empty()) {
                out_settings.llm_api_key = dec;
            }
        }
        return true;
    } catch (const std::exception& e) {
        log_warn(std::string("Failed to parse settings.json: ") + e.what());
        return false;
    }
}

bool save_app_settings(const AppSettings& s) {
    using nlohmann::json;
    const auto path = get_roaming_appdata_dir() / L"settings.json";
    try {
        json j = {
            {"version", TONEGRID_VERSION_STRING},
            {"capture_device_name", s.capture_device_name},
            {"playback_device_name", s.playback_device_name},
            {"input_channel_mode", s.input_channel_mode},
            {"buffer_size_index", s.buffer_size_index},
            {"exclusive_mode", s.exclusive_mode},
            {"input_gain_db", s.input_gain_db},
            {"output_gain_db", s.output_gain_db},
            {"noise_gate_enabled", s.noise_gate_enabled},
            {"noise_gate_threshold_db", s.noise_gate_threshold_db},
            {"paper_mode", s.paper_mode},
            {"stripboard_style", s.stripboard_style},
            {"default_author", s.default_author},
            {"window_x", s.window_x},
            {"window_y", s.window_y},
            {"window_w", s.window_w},
            {"window_h", s.window_h},
            {"window_maximized", s.window_maximized},
            {"last_nam_path", s.last_nam_path},
            {"last_ir_path", s.last_ir_path},
            {"last_di_path", s.last_di_path},
            {"recent_projects", s.recent_projects},
            {"llm_endpoint", s.llm_endpoint},
            {"llm_model", s.llm_model},
            {"llm_api_key_dpapi", dpapi_encrypt_to_b64(s.llm_api_key)},
        };

        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            log_warn("Could not write settings.json to " + wide_to_utf8_plat(path.wstring()));
            return false;
        }
        ofs << j.dump(2) << "\n";
        return true;
    } catch (const std::exception& e) {
        log_warn(std::string("Exception saving settings.json: ") + e.what());
        return false;
    }
}

void push_recent_project(AppSettings& settings, const std::string& utf8_path) {
    if (utf8_path.empty()) return;
    std::erase(settings.recent_projects, utf8_path);
    settings.recent_projects.insert(settings.recent_projects.begin(), utf8_path);
    if (settings.recent_projects.size() > 8) {
        settings.recent_projects.resize(8);
    }
}

} // namespace tonegrid::ui
