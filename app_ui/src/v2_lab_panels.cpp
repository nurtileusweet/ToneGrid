#include "v2_lab_panels.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace tonegrid::ui {

namespace {

constexpr const char* kBuildStepNames[7] = {
    "1. Track Cuts",
    "2. Jumpers",
    "3. IC Sockets",
    "4. Resistors",
    "5. Capacitors",
    "6. Diodes / Transistors",
    "7. Pots & Off-Board",
};

ImU32 parse_hex_color(const std::string& hex, ImU32 fallback) {
    if (hex.size() != 7 || hex[0] != '#') return fallback;
    unsigned int r = 0, g = 0, b = 0;
    if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
        return IM_COL32(r, g, b, 255);
    }
    return fallback;
}

void draw_bode_plot(const std::vector<dsp::spice::BodePoint>& pts, float height) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = std::max(180.0f, avail.x);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + w, p0.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, IM_COL32(18, 20, 28, 255), 6.0f);
    dl->AddRect(p0, p1, IM_COL32(55, 60, 78, 255), 6.0f);

    // Grid lines (-40, -20, 0, +20, +40 dB)
    constexpr float kDbMin = -40.0f;
    constexpr float kDbMax = 40.0f;
    for (int db = -40; db <= 40; db += 20) {
        const float y = p1.y - ((static_cast<float>(db) - kDbMin) / (kDbMax - kDbMin)) * (height - 18.0f) - 9.0f;
        dl->AddLine(ImVec2(p0.x + 28.0f, y), ImVec2(p1.x - 6.0f, y),
                    db == 0 ? IM_COL32(99, 102, 241, 140) : IM_COL32(45, 50, 66, 180), 1.0f);
        char lbl[16]{};
        std::snprintf(lbl, sizeof(lbl), "%+d", db);
        dl->AddText(ImVec2(p0.x + 3.0f, y - 6.0f), IM_COL32(140, 146, 164, 220), lbl);
    }

    if (pts.size() >= 2) {
        const float log_min = std::log10(20.0f);
        const float log_max = std::log10(18000.0f);
        std::vector<ImVec2> mag_poly;
        std::vector<ImVec2> phase_poly;
        mag_poly.reserve(pts.size());
        phase_poly.reserve(pts.size());

        for (const auto& pt : pts) {
            const float tx = std::clamp((std::log10(std::max(20.0f, pt.freq_hz)) - log_min) / (log_max - log_min), 0.0f, 1.0f);
            const float x = p0.x + 28.0f + tx * (w - 34.0f);
            const float tm = std::clamp((pt.mag_db - kDbMin) / (kDbMax - kDbMin), 0.0f, 1.0f);
            const float ym = p1.y - tm * (height - 18.0f) - 9.0f;
            mag_poly.emplace_back(x, ym);

            const float tp = std::clamp((pt.phase_deg + 180.0f) / 360.0f, 0.0f, 1.0f);
            const float yp = p1.y - tp * (height - 18.0f) - 9.0f;
            phase_poly.emplace_back(x, yp);
        }
        dl->AddPolyline(phase_poly.data(), static_cast<int>(phase_poly.size()),
                        IM_COL32(245, 158, 11, 145), ImDrawFlags_None, 1.4f);
        dl->AddPolyline(mag_poly.data(), static_cast<int>(mag_poly.size()),
                        IM_COL32(56, 189, 248, 255), ImDrawFlags_None, 2.2f);
    }
    dl->AddText(ImVec2(p0.x + 34.0f, p0.y + 4.0f), IM_COL32(56, 189, 248, 255), "Mag (dB)");
    dl->AddText(ImVec2(p0.x + 98.0f, p0.y + 4.0f), IM_COL32(245, 158, 11, 220), "Phase (deg)");
    ImGui::Dummy(ImVec2(w, height));
}

void draw_transfer_curve(const std::vector<dsp::spice::TransferPoint>& pts, float height) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = std::max(140.0f, avail.x);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + w, p0.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, IM_COL32(18, 20, 28, 255), 6.0f);
    dl->AddRect(p0, p1, IM_COL32(55, 60, 78, 255), 6.0f);

    const float mid_x = (p0.x + p1.x) * 0.5f;
    const float mid_y = (p0.y + p1.y) * 0.5f;
    dl->AddLine(ImVec2(p0.x + 6.0f, mid_y), ImVec2(p1.x - 6.0f, mid_y), IM_COL32(55, 60, 78, 180), 1.0f);
    dl->AddLine(ImVec2(mid_x, p0.y + 6.0f), ImVec2(mid_x, p1.y - 6.0f), IM_COL32(55, 60, 78, 180), 1.0f);

    if (pts.size() >= 2) {
        float max_out = 0.25f;
        for (const auto& pt : pts) max_out = std::max(max_out, std::fabs(pt.v_out));
        std::vector<ImVec2> poly;
        poly.reserve(pts.size());
        for (const auto& pt : pts) {
            const float nx = std::clamp(pt.v_in, -1.0f, 1.0f);
            const float ny = std::clamp(pt.v_out / max_out, -1.0f, 1.0f);
            poly.emplace_back(
                mid_x + nx * (w * 0.44f),
                mid_y - ny * (height * 0.42f));
        }
        dl->AddPolyline(poly.data(), static_cast<int>(poly.size()),
                        IM_COL32(52, 211, 153, 255), ImDrawFlags_None, 2.2f);
        char lbl[48]{};
        std::snprintf(lbl, sizeof(lbl), "V_in -> V_out (+/-%.2fV)", max_out);
        dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 4.0f), IM_COL32(180, 230, 210, 230), lbl);
    }
    ImGui::Dummy(ImVec2(w, height));
}

} // namespace

V2LabState::~V2LabState() {
    cancel_background_jobs();
}

void V2LabState::cancel_background_jobs() {
    analysis_cancel.store(true, std::memory_order_release);
    matcher_cancel.store(true, std::memory_order_release);
    if (analysis_future.valid()) {
        analysis_future.wait();
    }
    if (matcher_future.valid()) {
        matcher_future.wait();
    }
    analysis_running = false;
    matcher_running = false;
}

void V2LabState::reset_for_new_circuit(const std::string& project_name) {
    cancel_background_jobs();
    selected_probe_node = 1;
    probe_snapshot = dsp::spice::ProbeSnapshot{};
    mod_selected_comp_idx = 0;
    has_mod_a = false;
    has_mod_b = false;
    active_is_mod_b = false;
    mod_a_netlist = dsp::spice::CircuitNetlist{};
    mod_b_netlist = dsp::spice::CircuitNetlist{};
    battery_volts = 9.0f;
    battery_sag_ohms = 0.0f;
    tol_applied = false;
    nominal_backup = dsp::spice::CircuitNetlist{};
    analysis_result = dsp::spice::CircuitAnalysisResult{};
    analysis_dirty = true;
    matcher_selected_ids.clear();
    matcher_result = dsp::spice::ToneMatchResult{};
    matcher_progress.store(0.0f, std::memory_order_relaxed);
    enc_cfg.title = project_name.empty() ? "ToneGrid Pedal" : project_name;
    enc_cfg_initialized = true;
    build_step_done.fill(false);
}

void draw_build_guide_bar(
    V2LabState& state,
    CanvasViewport& viewport,
    const layout::Board& board,
    const ThemeFonts& fonts) {
    const int min_step = (board.type() == layout::BoardType::Breadboard) ? 1 : 0;
    if (viewport.build_guide_step < min_step) {
        viewport.build_guide_step = min_step;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.13f, 0.19f, 1.0f));
    if (ImGui::BeginChild("##BuildGuideBar", ImVec2(-1.0f, 36.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::Checkbox("DIY Build Guide", &viewport.build_guide_enabled);
        if (viewport.build_guide_enabled) {
            ImGui::SameLine(0.0f, 10.0f);
            if (ImGui::SmallButton("<##bgprev") && viewport.build_guide_step > min_step) {
                --viewport.build_guide_step;
            }
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::PushFont(fonts.semibold);
            ImGui::TextColored(ImVec4(0.98f, 0.80f, 0.08f, 1.0f), "%s", kBuildStepNames[viewport.build_guide_step]);
            ImGui::PopFont();
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton(">##bgnext") && viewport.build_guide_step < 6) {
                ++viewport.build_guide_step;
            }
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::Checkbox("Done##bgdone", &state.build_step_done[static_cast<std::size_t>(viewport.build_guide_step)]);

            int completed = 0;
            const int total_steps = 7 - min_step;
            for (int si = min_step; si < 7; ++si) {
                if (state.build_step_done[static_cast<std::size_t>(si)]) ++completed;
            }
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextDisabled("Progress: %d/%d | Cuts:%zu Wires:%zu Parts:%zu",
                                completed, total_steps, board.track_cuts().size(), board.jumpers().size(), board.components().size());
        } else {
            ImGui::SameLine(0.0f, 10.0f);
            if (viewport.tool == CanvasTool::Continuity) {
                ImGui::TextColored(ImVec4(0.22f, 0.82f, 0.98f, 1.0f),
                                   "Continuity Probe Active: click any hole/strip to trace net + multimeter BEEP!");
            } else {
                ImGui::TextDisabled("Enable DIY Build Guide for step-by-step soldering, or switch tool to Beep for continuity check.");
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void draw_di_looper_strip(
    dsp::Engine& engine,
    double active_sample_rate,
    const ThemeFonts& fonts) {
    auto& looper = engine.di_looper();
    const auto st = looper.state();
    const double secs = looper.loop_seconds(active_sample_rate);

    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("Pre-Chain Dry DI Mini-Looper (Hands-Free Tweaking)");
    ImGui::PopFont();

    if (st == dsp::LooperState::Recording) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.20f, 0.20f, 1.0f));
        if (ImGui::Button("Stop & Loop##lrec", ImVec2(106.0f, 0.0f))) {
            looper.stop_recording_and_play();
        }
        ImGui::PopStyleColor();
    } else {
        if (ImGui::Button("Rec Dry DI##lrec", ImVec2(92.0f, 0.0f))) {
            looper.start_recording();
        }
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (st == dsp::LooperState::Playing) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.68f, 0.35f, 1.0f));
        if (ImGui::Button("Looping...##lplay", ImVec2(88.0f, 0.0f))) {
            looper.toggle_play();
        }
        ImGui::PopStyleColor();
    } else {
        ImGui::BeginDisabled(looper.loop_frames() < 256U);
        if (ImGui::Button("Play Loop##lplay", ImVec2(82.0f, 0.0f))) {
            looper.toggle_play();
        }
        ImGui::EndDisabled();
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (ImGui::Button("Clear##lclr", ImVec2(54.0f, 0.0f))) {
        looper.clear();
    }
    ImGui::SameLine(0.0f, 8.0f);
    const double max_s = dsp::DiLooper::max_seconds(active_sample_rate);
    char ov[48]{};
    if (st == dsp::LooperState::Recording) {
        std::snprintf(ov, sizeof(ov), "REC %.1fs / %.1fs", secs, max_s);
    } else if (st == dsp::LooperState::Playing) {
        std::snprintf(ov, sizeof(ov), "LOOP %.1fs", secs);
    } else if (looper.loop_frames() >= 256U) {
        std::snprintf(ov, sizeof(ov), "READY %.1fs", secs);
    } else {
        std::snprintf(ov, sizeof(ov), "Empty");
    }
    ImGui::ProgressBar(
        st == dsp::LooperState::Recording ? static_cast<float>(secs / std::max(1.0, max_s)) : looper.progress_0_to_1(),
        ImVec2(-1.0f, 0.0f),
        ov);
}

void draw_v2_lab_workspace(
    V2LabState& state,
    dsp::Engine& engine,
    const layout::PsimProject& active_project,
    const layout::LayoutNetlist& active_layout_netlist,
    const layout::Board& active_board,
    double active_sample_rate,
    const ThemeFonts& fonts,
    const V2LabCallbacks& cb) {
    auto& slot0 = engine.spice_slot(0);
    const auto& netlist = slot0.netlist();
    const bool has_circuit = !netlist.components.empty() && !netlist.nodes.empty();

    // Poll async Bode/Transfer/Harmonics analyzer
    if (state.analysis_running && state.analysis_future.valid() &&
        state.analysis_future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        state.analysis_result = state.analysis_future.get();
        state.analysis_running = false;
    }

    // Poll async AI Tone Matcher
    if (state.matcher_running && state.matcher_future.valid() &&
        state.matcher_future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        state.matcher_result = state.matcher_future.get();
        state.matcher_running = false;
    }

    if (!state.enc_cfg_initialized) {
        state.enc_cfg.title = active_project.meta.name.empty() ? "ToneGrid Pedal" : active_project.meta.name;
        state.enc_cfg_initialized = true;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left_w = std::max(430.0f, avail.x * 0.48f);

    // ================= LEFT COLUMN: PROBE, MOD LAB, BATTERY/TOLERANCES, TONE MATCHER =================
    ImGui::BeginChild("##V2LabLeft", ImVec2(left_w, avail.y), ImGuiChildFlags_Borders);

    // --- 1. Virtual Probe (DC Bias Voltmeter + Node Oscilloscope) ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("1. Virtual Probe (DC Bias Voltmeter & Node Scope)");
    ImGui::PopFont();
    ImGui::Separator();

    if (has_circuit) {
        if (state.selected_probe_node == 0 || state.selected_probe_node >= netlist.nodes.size()) {
            state.selected_probe_node = netlist.output_node;
        }
        slot0.set_probe_node(state.selected_probe_node);
        slot0.get_probe_snapshot(state.probe_snapshot);

        const std::string cur_node_name =
            (state.selected_probe_node < netlist.nodes.size()) ? netlist.nodes[state.selected_probe_node].name : "out";
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::BeginCombo("Probe Node", cur_node_name.c_str())) {
            for (std::size_t ni = 1; ni < netlist.nodes.size(); ++ni) {
                const bool sel = (state.selected_probe_node == static_cast<dsp::spice::NodeId>(ni));
                if (ImGui::Selectable(netlist.nodes[ni].name.c_str(), sel)) {
                    state.selected_probe_node = static_cast<dsp::spice::NodeId>(ni);
                    slot0.set_probe_node(state.selected_probe_node);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::Checkbox("Voltage Heatmap", &state.heatmap_enabled);

        if (state.selected_probe_node < state.probe_snapshot.node_count) {
            const auto& nr = state.probe_snapshot.nodes[state.selected_probe_node];
            ImGui::PushFont(fonts.mono);
            ImGui::Text("DC Bias: %+6.2f V   |   Vpp: %5.2f V   |   Min/Max: %+.2f / %+.2f V",
                        nr.dc_bias_v, nr.vpp, nr.v_min, nr.v_max);
            ImGui::PopFont();
            if (nr.clipping) {
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextColored(ImVec4(0.95f, 0.28f, 0.28f, 1.0f), "[CLIPPING]");
            }
        }
        ImGui::PlotLines("##ProbeScope",
                         state.probe_snapshot.waveform.data(),
                         static_cast<int>(state.probe_snapshot.waveform.size()),
                         0, "Live Node Waveform (V)", -4.5f, 4.5f, ImVec2(-1.0f, 76.0f));
    } else {
        ImGui::TextDisabled("Load any SPICE circuit preset to probe node DC bias & waveforms.");
    }

    ImGui::Spacing();

    // --- 2. Live Mod Lab + Mod A / Mod B Snapshots & Solder Diff ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("2. Live Mod Lab (E12/E24 Hot-Swap & A/B Solder Diff)");
    ImGui::PopFont();
    ImGui::Separator();

    if (has_circuit) {
        std::vector<int> moddable;
        for (int i = 0; i < static_cast<int>(netlist.components.size()); ++i) {
            const auto t = netlist.components[static_cast<std::size_t>(i)].type;
            if (t == dsp::spice::ComponentType::Resistor ||
                t == dsp::spice::ComponentType::Capacitor ||
                t == dsp::spice::ComponentType::Diode) {
                moddable.push_back(i);
            }
        }

        if (!moddable.empty()) {
            if (state.mod_selected_comp_idx < 0 || state.mod_selected_comp_idx >= static_cast<int>(moddable.size())) {
                state.mod_selected_comp_idx = 0;
            }
            const int ci = moddable[static_cast<std::size_t>(state.mod_selected_comp_idx)];
            const auto& comp = netlist.components[static_cast<std::size_t>(ci)];

            std::string cur_lbl = comp.id + " (" +
                                  (comp.type == dsp::spice::ComponentType::Diode
                                       ? comp.diode.model
                                       : dsp::spice::format_compact_value(comp.type, comp.value)) +
                                  ")";
            ImGui::SetNextItemWidth(190.0f);
            if (ImGui::BeginCombo("Part##ModComp", cur_lbl.c_str())) {
                for (int mi = 0; mi < static_cast<int>(moddable.size()); ++mi) {
                    const auto& c = netlist.components[static_cast<std::size_t>(moddable[static_cast<std::size_t>(mi)])];
                    const std::string lbl = c.id + " (" +
                                            (c.type == dsp::spice::ComponentType::Diode
                                                 ? c.diode.model
                                                 : dsp::spice::format_compact_value(c.type, c.value)) +
                                            ")";
                    if (ImGui::Selectable(lbl.c_str(), mi == state.mod_selected_comp_idx)) {
                        state.mod_selected_comp_idx = mi;
                    }
                }
                ImGui::EndCombo();
            }
            const bool part_combo_hovered = ImGui::IsItemHovered();

            if (comp.type == dsp::spice::ComponentType::Diode) {
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::SetNextItemWidth(145.0f);
                if (ImGui::BeginCombo("##DiodePreset", comp.diode.model.c_str())) {
                    for (const auto& dp : dsp::spice::kDiodePresets) {
                        if (ImGui::Selectable(dp.name, comp.diode.model == dp.name)) {
                            auto mod = netlist;
                            mod.components[static_cast<std::size_t>(ci)].diode.model = dp.name;
                            mod.components[static_cast<std::size_t>(ci)].diode.saturation_current = dp.saturation_current;
                            mod.components[static_cast<std::size_t>(ci)].diode.ideality_factor = dp.ideality_factor;
                            if (cb.apply_netlist) cb.apply_netlist(mod, "Mod Lab: " + comp.id + " -> " + dp.name);
                            state.analysis_dirty = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            } else {
                ImGui::SameLine(0.0f, 6.0f);
                const bool step_dn = ImGui::Button("- Step##ModDn", ImVec2(58.0f, 0.0f));
                const bool dn_hovered = ImGui::IsItemHovered();
                ImGui::SameLine(0.0f, 3.0f);
                const bool step_up = ImGui::Button("+ Step##ModUp", ImVec2(58.0f, 0.0f));
                const bool up_hovered = ImGui::IsItemHovered();
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::Checkbox("E24", &state.mod_use_e24);

                int delta = step_up ? +1 : (step_dn ? -1 : 0);
                if ((part_combo_hovered || dn_hovered || up_hovered) && std::fabs(ImGui::GetIO().MouseWheel) > 0.1f) {
                    delta = (ImGui::GetIO().MouseWheel > 0.0f) ? +1 : -1;
                }
                if (delta != 0) {
                    const double min_v = (comp.type == dsp::spice::ComponentType::Capacitor) ? 10.0e-12 : 10.0;
                    const double max_v = (comp.type == dsp::spice::ComponentType::Capacitor) ? 1000.0e-6 : 10.0e6;
                    auto mod = netlist;
                    const double nv = dsp::spice::step_standard_value(comp.value, delta, state.mod_use_e24, min_v, max_v);
                    mod.components[static_cast<std::size_t>(ci)].value = nv;
                    if (cb.apply_netlist) {
                        cb.apply_netlist(mod, "Mod Lab: " + comp.id + " -> " + dsp::spice::format_compact_value(comp.type, nv));
                    }
                    state.analysis_dirty = true;
                }
            }

            // Mod A / Mod B Snapshot Bar
            if (ImGui::SmallButton("Save Mod A")) {
                state.mod_a_netlist = netlist;
                state.has_mod_a = true;
                state.active_is_mod_b = false;
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton("Save Mod B")) {
                state.mod_b_netlist = netlist;
                state.has_mod_b = true;
                state.active_is_mod_b = true;
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::BeginDisabled(!state.has_mod_a || !state.has_mod_b);
            if (ImGui::SmallButton(state.active_is_mod_b ? "Active: [B] -> Switch to A" : "Active: [A] -> Switch to B")) {
                state.active_is_mod_b = !state.active_is_mod_b;
                const auto& target = state.active_is_mod_b ? state.mod_b_netlist : state.mod_a_netlist;
                if (cb.apply_netlist) cb.apply_netlist(target, state.active_is_mod_b ? "Switched to Mod B" : "Switched to Mod A");
                state.analysis_dirty = true;
            }
            ImGui::EndDisabled();

            if (state.has_mod_a && state.has_mod_b) {
                const auto diffs = dsp::spice::diff_netlists(state.mod_a_netlist, state.mod_b_netlist);
                ImGui::PushFont(fonts.mono);
                if (diffs.empty()) {
                    ImGui::TextDisabled("Solder Diff (A -> B): identical.");
                } else {
                    ImGui::TextColored(ImVec4(0.98f, 0.80f, 0.08f, 1.0f), "Solder Diff (A -> B, %zu changes):", diffs.size());
                    for (const auto& d : diffs) {
                        ImGui::Text("  Replace %s: %s -> %s", d.component_id.c_str(), d.from_desc.c_str(), d.to_desc.c_str());
                    }
                }
                ImGui::PopFont();
            }
        }
    }

    ImGui::Spacing();

    // --- 3. Dying Battery (Voltage Sag) + Monte Carlo Component Tolerances ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("3. Dying Battery (Voltage Sag) & Component Tolerances");
    ImGui::PopFont();
    ImGui::Separator();

    bool bat_changed = false;
    ImGui::SetNextItemWidth(170.0f);
    bat_changed |= ImGui::SliderFloat("Battery (V)", &state.battery_volts, 4.0f, 18.0f, "%.1f V");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(140.0f);
    bat_changed |= ImGui::SliderFloat("Sag (Ohm)", &state.battery_sag_ohms, 0.0f, 250.0f, "%.0f R");
    if (bat_changed) {
        slot0.set_battery_sag(state.battery_volts, state.battery_sag_ohms);
        state.analysis_dirty = true;
    }
    if (ImGui::SmallButton("Dying 5.8V")) {
        state.battery_volts = 5.8f;
        state.battery_sag_ohms = 120.0f;
        slot0.set_battery_sag(state.battery_volts, state.battery_sag_ohms);
        state.analysis_dirty = true;
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::SmallButton("Fresh 9.0V")) {
        state.battery_volts = 9.0f;
        state.battery_sag_ohms = 0.0f;
        slot0.set_battery_sag(state.battery_volts, state.battery_sag_ohms);
        state.analysis_dirty = true;
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::SmallButton("18V Headroom")) {
        state.battery_volts = 18.0f;
        state.battery_sag_ohms = 0.0f;
        slot0.set_battery_sag(state.battery_volts, state.battery_sag_ohms);
        state.analysis_dirty = true;
    }

    ImGui::SetNextItemWidth(90.0f);
    ImGui::DragFloat("R +-%%", &state.tol_r_pct, 0.5f, 0.0f, 10.0f, "%.0f%%");
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::SetNextItemWidth(90.0f);
    ImGui::DragFloat("C +-%%", &state.tol_c_pct, 1.0f, 0.0f, 30.0f, "%.0f%%");
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::SmallButton("Roll Tolerances") && has_circuit) {
        if (!state.tol_applied) {
            state.nominal_backup = netlist;
            state.tol_applied = true;
        }
        state.tol_seed += 17U;
        const auto jittered = dsp::spice::apply_component_tolerances(
            state.nominal_backup,
            dsp::spice::ToleranceConfig{state.tol_r_pct, state.tol_c_pct, state.tol_active_pct},
            state.tol_seed);
        if (cb.apply_netlist) cb.apply_netlist(jittered, "Applied Monte Carlo tolerances (seed #" + std::to_string(state.tol_seed) + ")");
        state.analysis_dirty = true;
    }
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::BeginDisabled(!state.tol_applied);
    if (ImGui::SmallButton("Reset Nominal")) {
        state.tol_applied = false;
        if (cb.apply_netlist) cb.apply_netlist(state.nominal_backup, "Restored nominal component values");
        state.analysis_dirty = true;
    }
    ImGui::EndDisabled();

    ImGui::Spacing();

    // --- 4. AI Tone Matcher (Background Coordinate Descent over E12/E24) ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("4. AI Tone Matcher (Auto-Tune Parts to Reference)");
    ImGui::PopFont();
    ImGui::Separator();

    if (has_circuit) {
        ImGui::TextDisabled("Pick 1-5 parts allowed to change (R / C / Diode):");
        int shown = 0;
        for (const auto& c : netlist.components) {
            if (c.type != dsp::spice::ComponentType::Resistor &&
                c.type != dsp::spice::ComponentType::Capacitor &&
                c.type != dsp::spice::ComponentType::Diode) {
                continue;
            }
            bool checked = state.matcher_selected_ids.contains(c.id);
            if (shown > 0 && (shown % 6) != 0) ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Checkbox(c.id.c_str(), &checked)) {
                if (checked && state.matcher_selected_ids.size() < 6) {
                    state.matcher_selected_ids.insert(c.id);
                } else {
                    state.matcher_selected_ids.erase(c.id);
                }
            }
            if (++shown >= 18) break;
        }

        const auto* live_di = engine.di_player().current_di_clip_ui();
        const auto* live_ref = engine.di_player().current_ref_clip_ui();
        const bool has_real_pair =
            (live_di != nullptr && live_di->samples.size() >= 512 &&
             live_ref != nullptr && live_ref->samples.size() >= 512);
        if (has_real_pair) {
            ImGui::TextColored(ImVec4(0.13f, 0.77f, 0.37f, 1.0f),
                               "Source: Loaded DI (%zu fr) + Reference WAV (%zu fr)",
                               live_di->samples.size(), live_ref->samples.size());
        } else {
            ImGui::TextDisabled("Tip: Load DI + Ref WAV in Simulate to match your exact track (fallback: synthetic chord).");
        }

        if (!state.matcher_running) {
            ImGui::BeginDisabled(state.matcher_selected_ids.empty());
            if (ImGui::Button("Auto-Match Reference (E12/E24)", ImVec2(220.0f, 0.0f))) {
                double sr = (active_sample_rate > 0.0) ? active_sample_rate : 48000.0;
                std::vector<float> dry_di;
                std::vector<float> ref_sig;

                if (has_real_pair) {
                    // Use the actual loaded DI and Reference WAV clips (up to 8192 samples from active region)
                    sr = (live_di->sample_rate > 0) ? static_cast<double>(live_di->sample_rate) : sr;
                    const std::size_t n_avail = std::min(live_di->samples.size(), live_ref->samples.size());
                    const std::size_t offset = (n_avail > 16384) ? (n_avail / 4) : 0;
                    const std::size_t len = std::min<std::size_t>(8192, n_avail - offset);
                    dry_di.assign(live_di->samples.begin() + static_cast<std::ptrdiff_t>(offset),
                                  live_di->samples.begin() + static_cast<std::ptrdiff_t>(offset + len));
                    ref_sig.assign(live_ref->samples.begin() + static_cast<std::ptrdiff_t>(offset),
                                   live_ref->samples.begin() + static_cast<std::ptrdiff_t>(offset + len));
                } else {
                    // Explicit fallback when user hasn't loaded a DI + Ref pair yet
                    dry_di.resize(4096, 0.0f);
                    ref_sig.resize(4096, 0.0f);
                    for (std::size_t i = 0; i < dry_di.size(); ++i) {
                        const double t = static_cast<double>(i) / sr;
                        dry_di[i] = static_cast<float>(
                            0.18 * std::sin(2.0 * 3.14159265 * 110.0 * t) +
                            0.15 * std::sin(2.0 * 3.14159265 * 220.0 * t) +
                            0.12 * std::sin(2.0 * 3.14159265 * 330.0 * t) +
                            0.10 * std::sin(2.0 * 3.14159265 * 660.0 * t) +
                            0.08 * std::sin(2.0 * 3.14159265 * 1320.0 * t));
                        ref_sig[i] = std::tanh(dry_di[i] * 3.2f) * 0.65f;
                    }
                }

                dsp::spice::ToneMatchConfig cfg{};
                cfg.mutable_component_ids.assign(state.matcher_selected_ids.begin(), state.matcher_selected_ids.end());
                cfg.use_e24 = state.mod_use_e24;
                cfg.sample_rate = sr;
                const auto pinfo = slot0.info();
                for (std::size_t pi = 0; pi < pinfo.pots.size(); ++pi) {
                    cfg.pot_positions.push_back(slot0.pot_position(pi));
                }

                state.matcher_cancel.store(false, std::memory_order_release);
                state.matcher_progress.store(0.0f, std::memory_order_relaxed);
                state.matcher_running = true;
                dsp::spice::CircuitNetlist net_copy = netlist;
                state.matcher_future = std::async(
                    std::launch::async,
                    [net_copy = std::move(net_copy), dry_di = std::move(dry_di), ref_sig = std::move(ref_sig), cfg, &state]() {
                        return dsp::spice::run_tone_matcher(
                            net_copy, dry_di, ref_sig, cfg, &state.matcher_progress, &state.matcher_cancel);
                    });
            }
            ImGui::EndDisabled();
        } else {
            if (ImGui::Button("Cancel Match", ImVec2(110.0f, 0.0f))) {
                state.matcher_cancel.store(true, std::memory_order_release);
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::ProgressBar(state.matcher_progress.load(std::memory_order_relaxed), ImVec2(-1.0f, 0.0f));
        }

        if (state.matcher_result.success) {
            ImGui::TextColored(ImVec4(0.13f, 0.77f, 0.37f, 1.0f),
                               "Match Done (%d evals): RMSE %.2f dB -> %.2f dB",
                               state.matcher_result.evaluations,
                               state.matcher_result.initial_error_db,
                               state.matcher_result.final_error_db);
            ImGui::SameLine(0.0f, 8.0f);
            if (ImGui::SmallButton("Apply as Mod B")) {
                state.mod_a_netlist = netlist;
                state.has_mod_a = true;
                state.mod_b_netlist = state.matcher_result.matched_netlist;
                state.has_mod_b = true;
                state.active_is_mod_b = true;
                if (cb.apply_netlist) cb.apply_netlist(state.mod_b_netlist, "Applied AI Tone Matcher solution as Mod B!");
                state.analysis_dirty = true;
            }
        }
    }

    ImGui::EndChild();

    // ================= RIGHT COLUMN: BODE / TRANSFER / HARMONICS + ENCLOSURE + SMART BOM =================
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginChild("##V2LabRight", ImVec2(-1.0f, avail.y), ImGuiChildFlags_Borders);

    // --- 5. Live Bode Plot + Transfer Curve + Harmonics H1..H5 ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("5. Circuit Analyzer (Bode Mag/Phase, Transfer Curve & H2-H5)");
    ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    if ((ImGui::SmallButton("Run Sweep") || (state.analysis_dirty && !state.analysis_running)) && has_circuit) {
        state.analysis_dirty = false;
        state.analysis_cancel.store(false, std::memory_order_release);
        state.analysis_running = true;
        dsp::spice::CircuitNetlist net_copy = netlist;
        std::vector<float> pots;
        const auto pinfo = slot0.info();
        for (std::size_t pi = 0; pi < pinfo.pots.size(); ++pi) pots.push_back(slot0.pot_position(pi));
        const double sr = (active_sample_rate > 0.0) ? active_sample_rate : 48000.0;
        const double bv = state.battery_volts;
        const double sag = state.battery_sag_ohms;
        state.analysis_future = std::async(
            std::launch::async,
            [net_copy = std::move(net_copy), pots = std::move(pots), sr, bv, sag, &state]() {
                return dsp::spice::analyze_circuit(net_copy, pots, sr, bv, sag, &state.analysis_cancel);
            });
    }
    if (state.analysis_running) {
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextDisabled("Analyzing...");
    }
    ImGui::Separator();

    draw_bode_plot(state.analysis_result.bode, 125.0f);
    draw_transfer_curve(state.analysis_result.transfer, 115.0f);

    if (state.analysis_result.valid) {
        ImGui::PushFont(fonts.mono);
        ImGui::Text("THD: %.2f%%  |  Even/Odd Ratio: %.2f (%s)",
                    state.analysis_result.thd_percent,
                    state.analysis_result.even_odd_ratio,
                    state.analysis_result.even_odd_ratio >= 0.8f ? "Warm/Tube-like" : "Sym/Diode-like");
        ImGui::Text("H2: %+.1f dBc  H3: %+.1f dBc  H4: %+.1f dBc  H5: %+.1f dBc",
                    state.analysis_result.harmonics_db[1],
                    state.analysis_result.harmonics_db[2],
                    state.analysis_result.harmonics_db[3],
                    state.analysis_result.harmonics_db[4]);
        ImGui::PopFont();
    }

    ImGui::Spacing();

    // --- 6. Enclosure Designer (1590B / 1590BB / 125B) + Mechanical Clearance ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("6. Enclosure Designer (1590B / 1590BB / 125B) & Clearance");
    ImGui::PopFont();
    ImGui::Separator();

    static const char* kBoxNames[] = {"1590B (60.5x112.5mm)", "1590BB (94.5x120mm)", "125B (66.5x122mm)"};
    static const char* kKnobNames[] = {"Davies 1900H (13mm)", "MXR Fluted (19mm)", "Chicken Head (22mm)"};
    int box_i = static_cast<int>(state.enc_cfg.box_size);
    int knob_i = static_cast<int>(state.enc_cfg.knob_style);
    ImGui::SetNextItemWidth(165.0f);
    if (ImGui::Combo("Box", &box_i, kBoxNames, 3)) {
        state.enc_cfg.box_size = static_cast<layout::PedalBoxSize>(box_i);
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(165.0f);
    if (ImGui::Combo("Knobs", &knob_i, kKnobNames, 3)) {
        state.enc_cfg.knob_style = static_cast<layout::KnobStyle>(knob_i);
    }

    char title_buf[64]{};
    strncpy_s(title_buf, sizeof(title_buf), state.enc_cfg.title.c_str(), _TRUNCATE);
    ImGui::SetNextItemWidth(185.0f);
    if (ImGui::InputText("Decal Title", title_buf, sizeof(title_buf))) {
        state.enc_cfg.title = title_buf;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::SmallButton("Midnight")) { state.enc_cfg.paint_hex = "#1E293B"; state.enc_cfg.accent_hex = "#F59E0B"; }
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::SmallButton("Crimson")) { state.enc_cfg.paint_hex = "#7F1D1D"; state.enc_cfg.accent_hex = "#FDE68A"; }
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::SmallButton("Emerald")) { state.enc_cfg.paint_hex = "#064E3B"; state.enc_cfg.accent_hex = "#A7F3D0"; }

    const auto dims = active_board.dimensions();
    const auto clearance = layout::check_enclosure_clearance(
        state.enc_cfg, active_layout_netlist, dims.columns, dims.rows);
    if (clearance.fits) {
        ImGui::TextColored(ImVec4(0.13f, 0.77f, 0.37f, 1.0f),
                           "CLEARANCE OK: Board %.1fx%.1f mm fits inside %.1fx%.1f mm (Knob gap %.1f mm)",
                           clearance.board_w_mm, clearance.board_h_mm,
                           clearance.enclosure_w_mm, clearance.enclosure_h_mm,
                           clearance.min_knob_gap_mm);
    } else {
        for (const auto& w : clearance.warnings) {
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "! %s", w.c_str());
        }
    }

    if (ImGui::Button("Export 1:1 Decal + Drill SVG (with QR)...", ImVec2(275.0f, 0.0f))) {
        const std::string svg = layout::export_enclosure_decal_svg(state.enc_cfg, active_layout_netlist);
        if (cb.save_text_file) {
            cb.save_text_file(svg, L"SVG Vector Print (*.svg)\0*.svg\0All Files (*.*)\0*.*\0",
                              L"svg", L"Export 1:1 Enclosure Decal SVG", "Enclosure Decal SVG");
        }
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::Checkbox("Embed QR", &state.enc_cfg.include_qr);

    // Compact live swatch preview of painted box
    {
        const ImVec2 sp0 = ImGui::GetCursorScreenPos();
        const ImU32 body_col = parse_hex_color(state.enc_cfg.paint_hex, IM_COL32(30, 41, 59, 255));
        const ImU32 acc_col = parse_hex_color(state.enc_cfg.accent_hex, IM_COL32(245, 158, 11, 255));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(sp0, ImVec2(sp0.x + 120.0f, sp0.y + 22.0f), body_col, 4.0f);
        dl->AddRect(sp0, ImVec2(sp0.x + 120.0f, sp0.y + 22.0f), acc_col, 4.0f, 0, 1.5f);
        dl->AddText(ImVec2(sp0.x + 8.0f, sp0.y + 4.0f), IM_COL32(248, 250, 252, 255), state.enc_cfg.title.c_str());
        ImGui::Dummy(ImVec2(124.0f, 24.0f));
    }

    ImGui::Spacing();

    // --- 7. Smart BOM (Substitutions, Budget & Store Cart CSV Export) ---
    ImGui::PushFont(fonts.semibold);
    ImGui::TextUnformatted("7. Smart BOM (Substitutions, Budget & Store Export)");
    ImGui::PopFont();
    ImGui::Separator();

    const auto smart_bom = layout::generate_smart_bom(active_project);
    ImGui::Text("Parts: %d (~$%.2f) + Hardware ($%.2f) = Est. Total: $%.2f",
                smart_bom.total_parts, smart_bom.estimated_parts_usd,
                smart_bom.estimated_hardware_usd, smart_bom.estimated_total_usd);

    static const char* kStores[] = {"Tayda CSV", "Mouser CSV", "DigiKey CSV", "Chip & Dip CSV (RU)"};
    ImGui::SetNextItemWidth(160.0f);
    ImGui::Combo("##BomStore", &state.bom_store_idx, kStores, 4);
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button("Export Store Cart CSV...")) {
        const std::string csv = layout::export_smart_bom_csv(
            smart_bom, static_cast<layout::BomStoreFormat>(state.bom_store_idx));
        if (cb.save_text_file) {
            cb.save_text_file(csv, L"CSV Shopping Cart (*.csv)\0*.csv\0All Files (*.*)\0*.*\0",
                              L"csv", L"Export Smart BOM Store Cart", "Smart BOM CSV");
        }
    }

    if (ImGui::BeginTable("##SmartBomTbl", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          ImVec2(-1.0f, 115.0f))) {
        ImGui::TableSetupColumn("Qty", ImGuiTableColumnFlags_WidthFixed, 34.0f);
        ImGui::TableSetupColumn("Part", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Pkg", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn("Substitution / Note", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& item : smart_bom.items) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%dx", item.quantity);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%s %s", item.type.c_str(), item.value_display.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", item.footprint.c_str());
            ImGui::TableSetColumnIndex(3);
            if (!item.substitution_hint.empty()) {
                ImGui::TextColored(ImVec4(0.98f, 0.80f, 0.08f, 1.0f), "%s", item.substitution_hint.c_str());
            } else {
                ImGui::TextDisabled("Standard E12");
            }
        }
        ImGui::EndTable();
    }

    ImGui::EndChild();
}

} // namespace tonegrid::ui
