#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <unordered_set>
#include <vector>

#include "board_view.hpp"
#include "imgui.h"
#include "theme.hpp"
#include "tonegrid/dsp/engine.hpp"
#include "tonegrid/dsp/spice/circuit_analyzer.hpp"
#include "tonegrid/dsp/spice/tone_matcher.hpp"
#include "tonegrid/layout/enclosure_designer.hpp"
#include "tonegrid/layout/psim_project.hpp"
#include "tonegrid/layout/smart_bom.hpp"

namespace tonegrid::ui {

struct V2LabState {
    // 1. Virtual Probe & Heatmap
    bool heatmap_enabled = false;
    dsp::spice::NodeId selected_probe_node = 1;
    dsp::spice::ProbeSnapshot probe_snapshot{};

    // 2. Live Mod Lab + Mod A / Mod B Snapshots
    bool mod_use_e24 = false;
    int mod_selected_comp_idx = 0;
    bool has_mod_a = false;
    bool has_mod_b = false;
    bool active_is_mod_b = false;
    dsp::spice::CircuitNetlist mod_a_netlist{};
    dsp::spice::CircuitNetlist mod_b_netlist{};

    // 3. Dying Battery (Voltage Sag) & Monte Carlo Component Tolerances
    float battery_volts = 9.0f;
    float battery_sag_ohms = 0.0f;
    float tol_r_pct = 5.0f;
    float tol_c_pct = 10.0f;
    float tol_active_pct = 20.0f;
    std::uint32_t tol_seed = 1337U;
    bool tol_applied = false;
    dsp::spice::CircuitNetlist nominal_backup{};

    // 4. Live Bode / Transfer / Harmonics Analyzer (async background computation)
    dsp::spice::CircuitAnalysisResult analysis_result{};
    std::atomic<bool> analysis_cancel{false};
    std::future<dsp::spice::CircuitAnalysisResult> analysis_future;
    bool analysis_running = false;
    bool analysis_dirty = true;

    // 5. AI Tone Matcher (background E12/E24 coordinate descent)
    std::unordered_set<std::string> matcher_selected_ids;
    std::atomic<float> matcher_progress{0.0f};
    std::atomic<bool> matcher_cancel{false};
    std::future<dsp::spice::ToneMatchResult> matcher_future;
    dsp::spice::ToneMatchResult matcher_result{};
    bool matcher_running = false;

    // 6. Enclosure Designer (1590B / 1590BB / 125B) + Smart BOM
    layout::EnclosureDesignConfig enc_cfg{};
    bool enc_cfg_initialized = false;
    int bom_store_idx = 0;

    // 7. Step-by-Step DIY Build Guide checkboxes (7 stages)
    std::array<bool, 7> build_step_done{};

    V2LabState() = default;
    ~V2LabState();
    V2LabState(const V2LabState&) = delete;
    V2LabState& operator=(const V2LabState&) = delete;

    // Signals cancellation to background analyzer/matcher workers and waits cleanly.
    void cancel_background_jobs();

    // Resets per-circuit snapshots, tolerances, matcher selection, and enclosure title when loading a new preset.
    void reset_for_new_circuit(const std::string& project_name);
};

struct V2LabCallbacks {
    // Hot-swaps a modified CircuitNetlist directly into Slot 0 without blocking audio.
    std::function<void(const dsp::spice::CircuitNetlist&, const std::string& toast)> apply_netlist;
    // Saves a text file (SVG / CSV) via native Windows Save File Dialog.
    std::function<void(const std::string& content, const wchar_t* filter, const wchar_t* def_ext, const wchar_t* title, const std::string& kind)> save_text_file;
    // Triggers continuity multimeter beep.
    std::function<void()> trigger_beep;
};

// Renders the dedicated v2.0.0 Lab workspace (Virtual Probe, Live Mod Lab + A/B,
// Dying Battery & Tolerances, Bode/Transfer/Harmonics, AI Tone Matcher, Enclosure Designer & Smart BOM).
void draw_v2_lab_workspace(
    V2LabState& state,
    dsp::Engine& engine,
    const layout::PsimProject& active_project,
    const layout::LayoutNetlist& active_layout_netlist,
    const layout::Board& active_board,
    double active_sample_rate,
    const ThemeFonts& fonts,
    const V2LabCallbacks& cb);

// Renders the compact 7-step DIY Soldering Build Guide toolbar above Stripboard / Breadboard.
void draw_build_guide_bar(
    V2LabState& state,
    CanvasViewport& viewport,
    const layout::Board& board,
    const ThemeFonts& fonts);

// Renders the Pre-Chain Dry DI Mini-Looper strip inside the Simulate panel.
void draw_di_looper_strip(
    dsp::Engine& engine,
    double active_sample_rate,
    const ThemeFonts& fonts);

} // namespace tonegrid::ui
