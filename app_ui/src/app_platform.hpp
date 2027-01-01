#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace tonegrid::ui {

struct AppSettings {
    // Audio I/O preferences
    std::string capture_device_name;
    std::string playback_device_name;
    int input_channel_mode = 0;
    int buffer_size_index = 1; // 0=64, 1=128, 2=256, 3=512
    bool exclusive_mode = false;
    float input_gain_db = 0.0f;
    float output_gain_db = 0.0f;
    bool noise_gate_enabled = false;
    float noise_gate_threshold_db = -48.0f;

    // Editor & Constructor preferences
    bool paper_mode = true;
    int stripboard_style = 1; // 1 = Pedal1590B, 2 = Pedal1590BB
    std::string default_author = "ToneGrid User";

    // Window geometry
    int window_x = -1;
    int window_y = -1;
    int window_w = 1440;
    int window_h = 900;
    bool window_maximized = false;

    // Recent assets
    std::string last_nam_path;
    std::string last_ir_path;
    std::string last_di_path;
    std::vector<std::string> recent_projects;

    // AI Settings (API key encrypted on disk via Windows DPAPI CryptProtectData)
    std::string llm_endpoint =
        "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent";
    std::string llm_model = "gemini-2.5-flash";
    std::string llm_api_key; // In-memory plaintext ONLY; stored encrypted in settings.json
};

// Standard Windows user directories:
//   Roaming: %APPDATA%\ToneGrid       (settings.json, presets/, imgui.ini, autosave_recovery.psim)
//   Local:   %LOCALAPPDATA%\ToneGrid  (logs/tonegrid.log, logs/ToneGrid_crash_*.dmp)
[[nodiscard]] std::filesystem::path get_roaming_appdata_dir();
[[nodiscard]] std::filesystem::path get_user_presets_dir();
[[nodiscard]] std::filesystem::path get_autosave_recovery_path();
[[nodiscard]] std::filesystem::path get_imgui_ini_path();
[[nodiscard]] std::filesystem::path get_local_logs_dir();

// Thread-safe rotating file logger (%LOCALAPPDATA%\ToneGrid\logs\tonegrid.log) + Win32 SEH Minidump handler.
void init_logging_and_crash_handler();
void log_info(std::string_view msg) noexcept;
void log_warn(std::string_view msg) noexcept;
void log_error(std::string_view msg) noexcept;

// Persistent JSON configuration with Windows DPAPI encryption for API keys.
[[nodiscard]] bool load_app_settings(AppSettings& out_settings);
[[nodiscard]] bool save_app_settings(const AppSettings& settings);
void push_recent_project(AppSettings& settings, const std::string& utf8_path);

} // namespace tonegrid::ui
