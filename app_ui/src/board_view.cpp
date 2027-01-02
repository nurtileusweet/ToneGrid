#include "board_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <unordered_set>

#include "component_catalog.hpp"
#include "ic_database.hpp"
#include "theme.hpp"
#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::ui {

namespace {

float point_to_segment_dist(ImVec2 p, ImVec2 a, ImVec2 b) {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float wx = p.x - a.x;
    const float wy = p.y - a.y;
    const float len2 = vx * vx + vy * vy;
    const float t = (len2 > 1.0e-5f) ? std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f) : 0.0f;
    const float dx = p.x - (a.x + t * vx);
    const float dy = p.y - (a.y + t * vy);
    return std::sqrt(dx * dx + dy * dy);
}

ImVec2 grid_to_screen(ImVec2 board_origin, layout::GridPos p, layout::BoardType type, float pitch) {
    float y_extra = 0.0f;
    if (type == layout::BoardType::Breadboard) {
        if (p.row >= 2) y_extra += pitch * 0.45f;
        if (p.row >= 7) y_extra += pitch * 0.72f;
        if (p.row >= 12) y_extra += pitch * 0.45f;
    }
    return ImVec2(
        board_origin.x + (static_cast<float>(p.col) + 1.0f) * pitch,
        board_origin.y + (static_cast<float>(p.row) + 1.0f) * pitch + y_extra);
}

bool find_nearest_hole(
    ImVec2 mouse,
    ImVec2 board_origin,
    const layout::Board& board,
    float cell_pitch,
    float max_dist,
    layout::GridPos& out_pos) {
    const auto dims = board.dimensions();
    float best_dist = max_dist;
    bool found = false;
    for (int r = 0; r < dims.rows; ++r) {
        for (int c = 0; c < dims.columns; ++c) {
            const ImVec2 hp = grid_to_screen(board_origin, {c, r}, board.type(), cell_pitch);
            const float d = std::hypot(mouse.x - hp.x, mouse.y - hp.y);
            if (d < best_dist) {
                best_dist = d;
                out_pos = {c, r};
                found = true;
            }
        }
    }
    return found;
}

ImU32 color_for_terminal_net(const std::string& net) {
    if (net == "0" || net == "GND") return IM_COL32(59, 130, 246, 255);
    if (net == "vcc" || net == "VCC") return IM_COL32(239, 68, 68, 255);
    if (net == "in") return IM_COL32(34, 197, 94, 255);
    if (net == "out") return IM_COL32(245, 158, 11, 255);
    return colors::kAccent;
}

} // namespace

bool rotate_component_90_cw(layout::Board& board, std::string_view component_id) {
    auto* comp = board.find_component_mut(component_id);
    if (comp == nullptr || comp->pins.size() < 2) {
        return false;
    }

    const auto dims = board.dimensions();
    const layout::GridPos pivot = comp->pins.front().pos;
    std::vector<layout::GridPos> rotated;
    rotated.reserve(comp->pins.size());

    int min_c = 10000, max_c = -10000, min_r = 10000, max_r = -10000;
    for (const auto& pin : comp->pins) {
        const int dc = pin.pos.col - pivot.col;
        const int dr = pin.pos.row - pivot.row;
        // 90 deg clockwise in screen coordinates (col right, row down): (dc, dr) -> (-dr, dc)
        const layout::GridPos np{pivot.col - dr, pivot.row + dc};
        min_c = std::min(min_c, np.col);
        max_c = std::max(max_c, np.col);
        min_r = std::min(min_r, np.row);
        max_r = std::max(max_r, np.row);
        rotated.push_back(np);
    }

    // Shift into bounds if rotation clipped an edge
    int shift_c = 0;
    int shift_r = 0;
    if (min_c < 0) shift_c = -min_c;
    if (max_c + shift_c >= dims.columns) shift_c -= (max_c + shift_c - (dims.columns - 1));
    if (min_r < 0) shift_r = -min_r;
    if (max_r + shift_r >= dims.rows) shift_r -= (max_r + shift_r - (dims.rows - 1));

    for (std::size_t i = 0; i < rotated.size(); ++i) {
        const layout::GridPos candidate{rotated[i].col + shift_c, rotated[i].row + shift_r};
        if (!board.in_bounds(candidate)) {
            return false;
        }
        rotated[i] = candidate;
    }

    for (std::size_t i = 0; i < comp->pins.size(); ++i) {
        comp->pins[i].pos = rotated[i];
    }
    comp->rotation = (comp->rotation + 90) % 360;
    return true;
}

CanvasEditResult draw_interactive_board_canvas(
    layout::Board& board,
    const layout::ValidationResult& validation,
    CanvasViewport& viewport,
    ImVec2 canvas_size) {
    CanvasEditResult edit{};

    canvas_size.x = std::max(240.0f, canvas_size.x);
    canvas_size.y = std::max(200.0f, canvas_size.y);

    const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
    const ImVec2 canvas_max(canvas_min.x + canvas_size.x, canvas_min.y + canvas_size.y);
    ImGui::InvisibleButton("##infinite_board_canvas", canvas_size,
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonMiddle |
                               ImGuiButtonFlags_MouseButtonRight);

    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // 1. Infinite Canvas Zoom (mouse wheel centered on cursor) & Pan (middle or right mouse drag)
    if (hovered && io.MouseWheel != 0.0f) {
        const float old_zoom = viewport.zoom;
        const float factor = (io.MouseWheel > 0.0f) ? 1.12f : (1.0f / 1.12f);
        viewport.zoom = std::clamp(viewport.zoom * factor, 0.45f, 2.8f);
        const float scale = viewport.zoom / old_zoom;
        const float mx = mouse.x - canvas_min.x;
        const float my = mouse.y - canvas_min.y;
        viewport.pan.x = mx - (mx - viewport.pan.x) * scale;
        viewport.pan.y = my - (my - viewport.pan.y) * scale;
    }

    if ((hovered || ImGui::IsItemActive()) &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
         (ImGui::IsMouseDragging(ImGuiMouseButton_Right) && !viewport.has_wire_start))) {
        viewport.pan.x += io.MouseDelta.x;
        viewport.pan.y += io.MouseDelta.y;
    }

    const auto dims = board.dimensions();
    const float cell_pitch = 26.0f * viewport.zoom;
    const ImVec2 board_origin(canvas_min.x + viewport.pan.x, canvas_min.y + viewport.pan.y);

    // Nearest hole under cursor for snapping & tools
    layout::GridPos snap_hole{};
    const bool has_snap_hole =
        hovered && dims.columns > 0 && dims.rows > 0 &&
        find_nearest_hole(mouse, board_origin, board, cell_pitch, cell_pitch * 0.65f, snap_hole);

    // 2. Drag-and-Drop target from Left Component Catalog
    bool drag_drop_preview = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* preview_payload =
                ImGui::AcceptDragDropPayload(kCatalogDragDropPayload, ImGuiDragDropFlags_AcceptPeekOnly)) {
            if (preview_payload->DataSize == sizeof(int) && has_snap_hole) {
                drag_drop_preview = true;
            }
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kCatalogDragDropPayload)) {
            if (payload->DataSize == sizeof(int)) {
                layout::GridPos drop_pos = snap_hole;
                if (!has_snap_hole && dims.columns > 0 && dims.rows > 0) {
                    // Fallback to closest clamped hole if dropped near board edge
                    find_nearest_hole(mouse, board_origin, board, cell_pitch, 1.0e6f, drop_pos);
                }
                edit.dropped_catalog_index = *static_cast<const int*>(payload->Data);
                edit.dropped_hole = drop_pos;
                edit.board_mutated = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    // 3. Keyboard shortcuts: R = Rotate, Delete = Delete, Escape = Cancel Wire
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            viewport.has_wire_start = false;
            viewport.dragging_component = false;
            viewport.tool = CanvasTool::Select;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_R) && !viewport.selected_component_id.empty()) {
            if (rotate_component_90_cw(board, viewport.selected_component_id)) {
                edit.board_mutated = true;
                edit.status_message = "Rotated " + viewport.selected_component_id;
            }
        }
        if ((ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) &&
            !viewport.selected_component_id.empty()) {
            const std::string del_id = viewport.selected_component_id;
            if (board.remove_component(del_id)) {
                edit.board_mutated = true;
                edit.deleted_component_id = del_id;
                edit.status_message = "Deleted " + del_id;
                viewport.selected_component_id.clear();
            }
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(canvas_min, canvas_max, true);

    // 4. Deep graphite studio canvas + subtle infinite dot grid
    dl->AddRectFilled(canvas_min, canvas_max, colors::kBgCanvas);
    const float dot_step = 24.0f * viewport.zoom;
    if (dot_step >= 10.0f) {
        const float start_x = std::fmod(viewport.pan.x, dot_step);
        const float start_y = std::fmod(viewport.pan.y, dot_step);
        for (float x = canvas_min.x + start_x; x < canvas_max.x; x += dot_step) {
            for (float y = canvas_min.y + start_y; y < canvas_max.y; y += dot_step) {
                dl->AddCircleFilled(ImVec2(x, y), 1.1f, IM_COL32(46, 48, 60, 150), 4);
            }
        }
    }

    if (dims.columns <= 0 || dims.rows <= 0) {
        dl->PopClipRect();
        return edit;
    }

    const int total_holes = dims.columns * dims.rows;
    const bool has_val_maps =
        (static_cast<int>(validation.hole_island_id.size()) == total_holes) &&
        (static_cast<int>(validation.hole_net_name.size()) == total_holes);

    const float extra_h =
        (board.type() == layout::BoardType::Breadboard) ? (cell_pitch * 1.62f) : 0.0f;
    const ImVec2 board_min(board_origin.x + 4.0f, board_origin.y + 4.0f);
    const ImVec2 board_max(
        board_origin.x + static_cast<float>(dims.columns + 1) * cell_pitch + 4.0f,
        board_origin.y + static_cast<float>(dims.rows + 1) * cell_pitch + extra_h + 4.0f);

    // 5. Hit-testing, interactive tools (Select/Drag, Wire, TrackCut), & hover highlighting
    std::unordered_set<int> hovered_islands;
    std::string hovered_object_desc;
    std::string hovered_component_id;
    std::string hovered_pin_tooltip;

    if (hovered) {
        // Component hit-test
        for (const auto& comp : board.components()) {
            if (comp.pins.empty()) continue;
            bool hit = false;
            float min_x = 1.0e9f, min_y = 1.0e9f, max_x = -1.0e9f, max_y = -1.0e9f;
            for (const auto& pin : comp.pins) {
                const ImVec2 pt = grid_to_screen(board_origin, pin.pos, board.type(), cell_pitch);
                min_x = std::min(min_x, pt.x);
                min_y = std::min(min_y, pt.y);
                max_x = std::max(max_x, pt.x);
                max_y = std::max(max_y, pt.y);
                if (std::hypot(mouse.x - pt.x, mouse.y - pt.y) <= 9.0f * viewport.zoom) {
                    hit = true;
                    if (comp.type == "OpAmp" || comp.type == "IC") {
                        hovered_pin_tooltip = comp.id + " (" + comp.value_label + ") " +
                                              describe_ic_pin(comp.value_label, pin.pin_name) +
                                              " | Net: " + (pin.net_name.empty() ? "(floating)" : pin.net_name);
                    } else {
                        hovered_pin_tooltip = comp.id + " Pin '" + pin.pin_name + "' -> Net: " +
                                              (pin.net_name.empty() ? "(floating)" : pin.net_name);
                    }
                }
            }
            if (!hit && comp.pins.size() >= 2) {
                if (comp.pins.size() >= 4) {
                    // Bounding box hit for DIP-8 ICs
                    const float pad = 6.0f * viewport.zoom;
                    if (mouse.x >= min_x - pad && mouse.x <= max_x + pad &&
                        mouse.y >= min_y - pad && mouse.y <= max_y + pad) {
                        hit = true;
                    }
                } else {
                    for (std::size_t i = 0; i + 1 < comp.pins.size(); ++i) {
                        const ImVec2 pa = grid_to_screen(board_origin, comp.pins[i].pos, board.type(), cell_pitch);
                        const ImVec2 pb = grid_to_screen(board_origin, comp.pins[i + 1].pos, board.type(), cell_pitch);
                        if (point_to_segment_dist(mouse, pa, pb) <= 11.0f * viewport.zoom) {
                            hit = true;
                            break;
                        }
                    }
                }
            }
            if (hit) {
                hovered_component_id = comp.id;
                hovered_object_desc = comp.id + " (" + comp.type + " " +
                                      format_value_label(comp.type, comp.value_label) + ")";
                if (has_val_maps) {
                    for (const auto& pin : comp.pins) {
                        if (board.in_bounds(pin.pos)) {
                            const int idx = board.hole_index(pin.pos);
                            const int isl = validation.hole_island_id[static_cast<std::size_t>(idx)];
                            if (isl >= 0) hovered_islands.insert(isl);
                        }
                    }
                }
                break;
            }
        }

        // Handle Continuity Probe tool ("Режим прозвонки"): lock island + list connected pins + trigger beep
        if (viewport.tool == CanvasTool::Continuity && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && has_snap_hole && has_val_maps) {
            const int idx = board.hole_index(snap_hole);
            const int isl = validation.hole_island_id[static_cast<std::size_t>(idx)];
            if (isl >= 0) {
                viewport.continuity_island_id = isl;
                viewport.continuity_net_name = validation.hole_net_name[static_cast<std::size_t>(idx)];
                std::string pins_summary;
                int pin_hits = 0;
                for (const auto& c : board.components()) {
                    for (const auto& p : c.pins) {
                        if (board.in_bounds(p.pos) &&
                            validation.hole_island_id[static_cast<std::size_t>(board.hole_index(p.pos))] == isl) {
                            if (pin_hits > 0) pins_summary += ", ";
                            pins_summary += c.id + "." + p.pin_name;
                            ++pin_hits;
                        }
                    }
                }
                edit.continuity_beep_triggered = true;
                edit.status_message = "BEEP! Net [" +
                                      (viewport.continuity_net_name == "0" ? std::string("GND") : viewport.continuity_net_name) +
                                      "] (" + std::to_string(pin_hits) + " pins): " + pins_summary;
            }
        }

        // Handle tools on left click / drag
        if (viewport.tool == CanvasTool::Select) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                viewport.selected_component_id = hovered_component_id;
                if (!hovered_component_id.empty() && has_snap_hole) {
                    if (const auto* comp = board.find_component_mut(hovered_component_id)) {
                        viewport.dragging_component = true;
                        viewport.dragging_id = hovered_component_id;
                        viewport.drag_anchor_hole = snap_hole;
                        viewport.drag_orig_pins.clear();
                        for (const auto& pin : comp->pins) {
                            viewport.drag_orig_pins.push_back(pin.pos);
                        }
                    }
                }
            }
            if (viewport.dragging_component) {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && has_snap_hole) {
                    const int dcol = snap_hole.col - viewport.drag_anchor_hole.col;
                    const int drow = snap_hole.row - viewport.drag_anchor_hole.row;
                    if (auto* comp = board.find_component_mut(viewport.dragging_id)) {
                        if (comp->pins.size() == viewport.drag_orig_pins.size()) {
                            bool all_in_bounds = true;
                            bool moved = false;
                            for (std::size_t i = 0; i < comp->pins.size(); ++i) {
                                const layout::GridPos np{
                                    viewport.drag_orig_pins[i].col + dcol,
                                    viewport.drag_orig_pins[i].row + drow};
                                if (!board.in_bounds(np)) {
                                    all_in_bounds = false;
                                    break;
                                }
                                if (!(comp->pins[i].pos == np)) moved = true;
                            }
                            if (all_in_bounds && moved) {
                                for (std::size_t i = 0; i < comp->pins.size(); ++i) {
                                    comp->pins[i].pos = {
                                        viewport.drag_orig_pins[i].col + dcol,
                                        viewport.drag_orig_pins[i].row + drow};
                                }
                                edit.board_mutated = true;
                                edit.status_message = "Moved " + comp->id;
                            }
                        }
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    viewport.dragging_component = false;
                    viewport.dragging_id.clear();
                }
            }
        } else if (viewport.tool == CanvasTool::Wire) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                if (viewport.has_wire_start) {
                    viewport.has_wire_start = false;
                } else if (has_snap_hole && board.remove_jumper_at(snap_hole)) {
                    edit.board_mutated = true;
                    edit.status_message = "Removed wire";
                }
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && has_snap_hole) {
                if (!viewport.has_wire_start) {
                    viewport.has_wire_start = true;
                    viewport.wire_start = snap_hole;
                } else {
                    if (!(viewport.wire_start == snap_hole)) {
                        board.add_jumper(viewport.wire_start, snap_hole);
                        edit.board_mutated = true;
                        edit.status_message = "Added wire";
                    }
                    viewport.has_wire_start = false;
                }
            }
        } else if (viewport.tool == CanvasTool::TrackCut) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && has_snap_hole &&
                board.type() == layout::BoardType::Stripboard) {
                board.toggle_track_cut(snap_hole);
                edit.board_mutated = true;
                edit.status_message = board.has_track_cut(snap_hole) ? "Added track cut" : "Removed track cut";
            }
        }

        // Hole hover net inspection
        if (has_val_maps) {
            layout::GridPos exact_hole{};
            if (find_nearest_hole(mouse, board_origin, board, cell_pitch, cell_pitch * 0.42f, exact_hole)) {
                const int idx = board.hole_index(exact_hole);
                const int isl = validation.hole_island_id[static_cast<std::size_t>(idx)];
                if (isl >= 0) {
                    hovered_islands.clear();
                    hovered_islands.insert(isl);
                    const std::string& net = validation.hole_net_name[static_cast<std::size_t>(idx)];
                    hovered_object_desc = "Hole (" + std::to_string(exact_hole.col) + ", " +
                                          std::to_string(exact_hole.row) + ") | Net: " +
                                          (net.empty() ? "(unused)" : net);
                }
            }
            if (hovered_islands.empty()) {
                for (std::size_t i = 0; i < board.jumpers().size(); ++i) {
                    const auto& j = board.jumpers()[i];
                    const ImVec2 pa = grid_to_screen(board_origin, j.a, board.type(), cell_pitch);
                    const ImVec2 pb = grid_to_screen(board_origin, j.b, board.type(), cell_pitch);
                    if (point_to_segment_dist(mouse, pa, pb) <= 7.0f * viewport.zoom) {
                        const int idx = board.hole_index(j.a);
                        const int isl = validation.hole_island_id[static_cast<std::size_t>(idx)];
                        if (isl >= 0) {
                            hovered_islands.insert(isl);
                            hovered_object_desc = "Wire #" + std::to_string(i + 1) +
                                                  " | Net: " + validation.hole_net_name[static_cast<std::size_t>(idx)];
                        }
                        break;
                    }
                }
            }
        }
    }

    if (viewport.continuity_island_id >= 0) {
        hovered_islands.insert(viewport.continuity_island_id);
    }

    auto is_hole_highlighted = [&](int idx) -> bool {
        if (!has_val_maps || idx < 0 || idx >= total_holes) return false;
        const int isl = validation.hole_island_id[static_cast<std::size_t>(idx)];
        return isl >= 0 && hovered_islands.contains(isl);
    };

    auto is_hole_shorted = [&](int idx) -> bool {
        if (!has_val_maps || idx < 0 || idx >= total_holes) return false;
        return validation.hole_net_name[static_cast<std::size_t>(idx)] == "SHORT";
    };

    // 6. Board substrate with subtle drop shadow
    dl->AddRectFilled(
        ImVec2(board_min.x + 6.0f, board_min.y + 8.0f),
        ImVec2(board_max.x + 6.0f, board_max.y + 8.0f),
        IM_COL32(0, 0, 0, 110),
        10.0f);

    if (board.type() == layout::BoardType::Stripboard) {
        dl->AddRectFilled(board_min, board_max, IM_COL32(72, 52, 32, 255), 10.0f);
        dl->AddRect(board_min, board_max, IM_COL32(126, 94, 58, 255), 10.0f, 0, 1.5f);
    } else {
        dl->AddRectFilled(board_min, board_max, IM_COL32(236, 236, 232, 255), 10.0f);
        dl->AddRect(board_min, board_max, IM_COL32(158, 160, 168, 255), 10.0f, 0, 1.5f);
        const float trench_y0 = grid_to_screen(board_origin, {0, 6}, board.type(), cell_pitch).y + cell_pitch * 0.45f;
        const float trench_y1 = grid_to_screen(board_origin, {0, 7}, board.type(), cell_pitch).y - cell_pitch * 0.45f;
        dl->AddRectFilled(
            ImVec2(board_min.x + 10.0f, trench_y0),
            ImVec2(board_max.x - 10.0f, trench_y1),
            IM_COL32(198, 200, 206, 255),
            3.0f);
    }

    auto hole_heatmap_col = [&](int idx, ImU32 fallback) -> ImU32 {
        if (!viewport.heatmap_enabled || !has_val_maps || idx < 0 || idx >= total_holes) return fallback;
        const std::string& net = validation.hole_net_name[static_cast<std::size_t>(idx)];
        const auto it = viewport.net_heat_0_to_1.find(net);
        if (it == viewport.net_heat_0_to_1.end()) return fallback;
        const float h = std::clamp(it->second, 0.0f, 1.0f);
        if (h < 0.4f) {
            const float t = h / 0.4f;
            return IM_COL32(static_cast<int>(50 + t * 20), static_cast<int>(150 + t * 65), static_cast<int>(245 - t * 65), 240);
        }
        const float t = (h - 0.4f) / 0.6f;
        return IM_COL32(static_cast<int>(70 + t * 180), static_cast<int>(215 - t * 150), static_cast<int>(180 - t * 155), 245);
    };

    // 7. Copper strips / breadboard rails
    if (board.type() == layout::BoardType::Stripboard) {
        for (int r = 0; r < dims.rows; ++r) {
            for (int c = 0; c + 1 < dims.columns; ++c) {
                const int idx0 = board.hole_index({c, r});
                if (board.has_track_cut({c, r}) || board.has_track_cut({c + 1, r})) continue;
                const ImVec2 p0 = grid_to_screen(board_origin, {c, r}, board.type(), cell_pitch);
                const ImVec2 p1 = grid_to_screen(board_origin, {c + 1, r}, board.type(), cell_pitch);

                ImU32 col = hole_heatmap_col(idx0, IM_COL32(174, 126, 66, 195));
                float thickness = viewport.heatmap_enabled ? (cell_pitch * 0.42f) : (cell_pitch * 0.34f);
                if (is_hole_shorted(idx0)) {
                    col = colors::kDanger;
                    thickness = cell_pitch * 0.46f;
                } else if (is_hole_highlighted(idx0)) {
                    col = IM_COL32(99, 210, 255, 245);
                    thickness = cell_pitch * 0.46f;
                }
                dl->AddLine(p0, p1, col, thickness);
            }
        }
    } else {
        for (int r : {0, 1, 12, 13}) {
            if (r >= dims.rows) continue;
            const ImVec2 p0 = grid_to_screen(board_origin, {0, r}, board.type(), cell_pitch);
            const ImVec2 p1 = grid_to_screen(board_origin, {dims.columns - 1, r}, board.type(), cell_pitch);
            const int idx0 = board.hole_index({0, r});
            ImU32 rail_col = (r == 0 || r == 12) ? IM_COL32(224, 68, 62, 185) : IM_COL32(55, 122, 226, 185);
            if (is_hole_shorted(idx0)) rail_col = colors::kDanger;
            else if (is_hole_highlighted(idx0)) rail_col = colors::kAccent;
            dl->AddLine(p0, p1, rail_col, 3.5f * viewport.zoom);
        }
        for (int c = 0; c < dims.columns; ++c) {
            for (const auto [r_start, r_end] : {std::pair{2, 6}, std::pair{7, 11}}) {
                const int idx0 = board.hole_index({c, r_start});
                const ImVec2 p0 = grid_to_screen(board_origin, {c, r_start}, board.type(), cell_pitch);
                const ImVec2 p1 = grid_to_screen(board_origin, {c, r_end}, board.type(), cell_pitch);
                ImU32 col = IM_COL32(180, 184, 192, 110);
                float width = 3.5f * viewport.zoom;
                if (is_hole_shorted(idx0)) {
                    col = colors::kDanger;
                    width = 7.0f * viewport.zoom;
                } else if (is_hole_highlighted(idx0)) {
                    col = IM_COL32(99, 102, 241, 220);
                    width = 7.0f * viewport.zoom;
                }
                dl->AddLine(p0, p1, col, width);
            }
        }
    }

    // 8. Holes & track cuts
    for (int r = 0; r < dims.rows; ++r) {
        for (int c = 0; c < dims.columns; ++c) {
            const ImVec2 hp = grid_to_screen(board_origin, {c, r}, board.type(), cell_pitch);
            const int idx = board.hole_index({c, r});
            if (board.has_track_cut({c, r})) {
                const float s = cell_pitch * 0.28f;
                if (viewport.build_guide_enabled && viewport.build_guide_step == 0) {
                    // Step 1 (Track Cuts): vivid amber beacon ring around every copper track cut!
                    dl->AddCircleFilled(hp, s + 6.0f * viewport.zoom, IM_COL32(250, 204, 21, 75), 18);
                    dl->AddCircle(hp, s + 6.0f * viewport.zoom, IM_COL32(250, 204, 21, 255), 18, 2.2f);
                }
                dl->AddCircleFilled(hp, s + 1.5f, IM_COL32(196, 44, 42, 255), 16);
                dl->AddLine(ImVec2(hp.x - s, hp.y - s), ImVec2(hp.x + s, hp.y + s), IM_COL32(255, 240, 240, 255), 2.0f);
                dl->AddLine(ImVec2(hp.x + s, hp.y - s), ImVec2(hp.x - s, hp.y + s), IM_COL32(255, 240, 240, 255), 2.0f);
            } else {
                const bool hi = is_hole_highlighted(idx);
                const bool sh = is_hole_shorted(idx);
                if (board.type() == layout::BoardType::Stripboard) {
                    const ImU32 ring_col = sh ? colors::kDanger
                                              : (hi ? IM_COL32(125, 232, 255, 255) : IM_COL32(218, 176, 110, 255));
                    dl->AddCircleFilled(hp, cell_pitch * 0.23f, ring_col, 14);
                    dl->AddCircleFilled(hp, cell_pitch * 0.11f, IM_COL32(28, 22, 16, 255), 12);
                } else {
                    const float hs = cell_pitch * 0.16f;
                    const ImU32 hole_col = sh ? colors::kDanger
                                              : (hi ? colors::kAccent : IM_COL32(58, 62, 70, 255));
                    dl->AddRectFilled(ImVec2(hp.x - hs, hp.y - hs), ImVec2(hp.x + hs, hp.y + hs), hole_col, 1.0f);
                }
            }
        }
    }

    // Visual snap reticle for Drag-and-Drop / Wire Tool / Cut Tool
    if (has_snap_hole && (drag_drop_preview || viewport.tool == CanvasTool::Wire || viewport.tool == CanvasTool::TrackCut)) {
        const ImVec2 sp = grid_to_screen(board_origin, snap_hole, board.type(), cell_pitch);
        const ImU32 reticle_col =
            (viewport.tool == CanvasTool::TrackCut) ? colors::kDanger : colors::kAccent;
        dl->AddCircle(sp, cell_pitch * 0.36f, reticle_col, 18, 2.2f);
    }

    // 9. Jumper wires
    const bool highlight_jumpers = (viewport.build_guide_enabled && viewport.build_guide_step == 1);
    for (const auto& j : board.jumpers()) {
        if (!board.in_bounds(j.a) || !board.in_bounds(j.b)) continue;
        const ImVec2 pa = grid_to_screen(board_origin, j.a, board.type(), cell_pitch);
        const ImVec2 pb = grid_to_screen(board_origin, j.b, board.type(), cell_pitch);
        const int idx = board.hole_index(j.a);
        const ImU32 col = is_hole_shorted(idx)
                              ? colors::kDanger
                              : (highlight_jumpers
                                     ? IM_COL32(250, 204, 21, 255)
                                     : (is_hole_highlighted(idx) ? IM_COL32(110, 235, 255, 255)
                                                                 : IM_COL32(242, 128, 48, 255)));
        if (highlight_jumpers) {
            dl->AddLine(pa, pb, IM_COL32(250, 204, 21, 95), 9.0f * viewport.zoom);
        }
        dl->AddLine(pa, pb, IM_COL32(14, 16, 20, 170), 5.5f * viewport.zoom);
        dl->AddLine(pa, pb, col, (highlight_jumpers ? 4.0f : 3.0f) * viewport.zoom);
        dl->AddCircleFilled(pa, (highlight_jumpers ? 5.2f : 3.8f) * viewport.zoom, col, 12);
        dl->AddCircleFilled(pb, (highlight_jumpers ? 5.2f : 3.8f) * viewport.zoom, col, 12);
    }

    // Live rubber-band wire preview while drawing
    if (viewport.tool == CanvasTool::Wire && viewport.has_wire_start && board.in_bounds(viewport.wire_start)) {
        const ImVec2 pa = grid_to_screen(board_origin, viewport.wire_start, board.type(), cell_pitch);
        const ImVec2 pb = has_snap_hole
                              ? grid_to_screen(board_origin, snap_hole, board.type(), cell_pitch)
                              : mouse;
        dl->AddLine(pa, pb, IM_COL32(99, 102, 241, 220), 3.2f * viewport.zoom);
        dl->AddCircleFilled(pa, 4.5f * viewport.zoom, colors::kAccent, 12);
        dl->AddCircleFilled(pb, 4.5f * viewport.zoom, colors::kLedGreen, 12);
    }

    // 10. External terminals with high-contrast badge pills (readable on BOTH light breadboard and dark stripboard!)
    std::vector<ImVec4> placed_label_rects;
    auto rects_overlap = [](const ImVec4& a, const ImVec4& b) -> bool {
        return !(a.z + 3.0f < b.x || a.x - 3.0f > b.z || a.w + 2.0f < b.y || a.y - 2.0f > b.w);
    };

    for (const auto& term : board.terminals()) {
        if (!board.in_bounds(term.pos)) continue;
        const ImVec2 pt = grid_to_screen(board_origin, term.pos, board.type(), cell_pitch);
        const ImU32 col = color_for_terminal_net(term.net_name);
        dl->AddCircleFilled(pt, 6.8f * viewport.zoom, col, 16);
        dl->AddCircle(pt, 6.8f * viewport.zoom, IM_COL32(255, 255, 255, 235), 16, 1.5f);
        if (viewport.show_labels) {
            std::string tag = term.net_name;
            if (tag == "0") tag = "GND";
            else if (tag == "in") tag = "IN";
            else if (tag == "out") tag = "OUT";
            else if (tag == "vcc") tag = "+V";
            const ImVec2 ts = ImGui::CalcTextSize(tag.c_str());
            const float lx = pt.x - ts.x * 0.5f;
            const float ly = pt.y - ts.y - 10.0f * viewport.zoom;
            const ImVec4 pill(lx - 4.0f, ly - 1.5f, lx + ts.x + 4.0f, ly + ts.y + 1.5f);
            dl->AddRectFilled(ImVec2(pill.x, pill.y), ImVec2(pill.z, pill.w), IM_COL32(16, 18, 26, 235), 4.0f);
            dl->AddRect(ImVec2(pill.x, pill.y), ImVec2(pill.z, pill.w), col, 4.0f, 0, 1.2f);
            dl->AddText(ImVec2(lx, ly), IM_COL32(248, 250, 252, 255), tag.c_str());
            placed_label_rects.push_back(pill);
        }
    }

    // Collect deferred component labels for a dedicated non-overlapping pass after all bodies are drawn
    struct PendingLabel {
        std::string text;
        ImVec2 anchor;
        float min_y = 0.0f;
        float max_y = 0.0f;
        bool is_selected = false;
    };
    std::vector<PendingLabel> pending_labels;
    const bool show_full_values = viewport.show_values || (viewport.zoom >= 1.40f);

    // 11. Placed components with realistic vector graphics
    auto matches_build_step = [&](const std::string& type) -> bool {
        if (!viewport.build_guide_enabled) return true;
        switch (viewport.build_guide_step) {
        case 2: return (type == "OpAmp" || type == "IC" || type == "Tube");
        case 3: return (type == "R");
        case 4: return (type == "C");
        case 5: return (type == "Diode" || type == "BJT" || type == "JFET" || type == "MOSFET");
        case 6: return (type == "Pot" || type == "Switch");
        default: return false; // Steps 0 (Cuts) & 1 (Jumpers) highlight board cuts / wires
        }
    };

    for (const auto& comp : board.components()) {
        if (comp.pins.empty()) continue;

        const bool is_selected = (comp.id == viewport.selected_component_id);
        const bool build_active = matches_build_step(comp.type);
        std::vector<ImVec2> pts;
        pts.reserve(comp.pins.size());
        float cx = 0.0f;
        float cy = 0.0f;
        float min_x = 1.0e9f, min_y = 1.0e9f, max_x = -1.0e9f, max_y = -1.0e9f;
        for (const auto& pin : comp.pins) {
            const ImVec2 pt = grid_to_screen(board_origin, pin.pos, board.type(), cell_pitch);
            pts.push_back(pt);
            cx += pt.x;
            cy += pt.y;
            min_x = std::min(min_x, pt.x);
            min_y = std::min(min_y, pt.y);
            max_x = std::max(max_x, pt.x);
            max_y = std::max(max_y, pt.y);
        }
        cx /= static_cast<float>(pts.size());
        cy /= static_cast<float>(pts.size());

        if (viewport.build_guide_enabled && build_active) {
            const float pad = 12.0f * viewport.zoom;
            dl->AddRectFilled(
                ImVec2(min_x - pad, min_y - pad),
                ImVec2(max_x + pad, max_y + pad),
                IM_COL32(250, 204, 21, 52),
                6.0f);
            dl->AddRect(
                ImVec2(min_x - pad, min_y - pad),
                ImVec2(max_x + pad, max_y + pad),
                IM_COL32(250, 204, 21, 235),
                6.0f,
                0,
                2.2f);
            // Polarity / pinout callout badges during Capacitor (Step 4) & Diode/Transistor (Step 5) build stages
            const bool show_polarity =
                (viewport.build_guide_step == 5 &&
                 (comp.type == "Diode" || comp.type == "BJT" || comp.type == "JFET" || comp.type == "MOSFET")) ||
                (viewport.build_guide_step == 4 && comp.type == "C" &&
                 infer_footprint("C", comp.value_label) == "ELECTROLYTIC");
            if (show_polarity) {
                for (std::size_t pi = 0; pi < comp.pins.size() && pi < pts.size(); ++pi) {
                    std::string tag = comp.pins[pi].pin_name;
                    if (comp.type == "Diode") tag = (pi == 0) ? "+" : "K";
                    else if (comp.type == "C") tag = (pi == 0) ? "+" : "-";
                    const ImVec2 p = pts[pi];
                    dl->AddCircleFilled(ImVec2(p.x + 8.0f, p.y - 8.0f), 6.5f, IM_COL32(18, 20, 30, 235), 10);
                    dl->AddText(ImVec2(p.x + 4.5f, p.y - 14.5f), IM_COL32(250, 204, 21, 255), tag.c_str());
                }
            }
        } else if (viewport.build_guide_enabled && !build_active) {
            // Subtle dim mask over inactive parts so current build step pops visually
            const float pad = 6.0f * viewport.zoom;
            dl->AddRectFilled(
                ImVec2(min_x - pad, min_y - pad),
                ImVec2(max_x + pad, max_y + pad),
                IM_COL32(15, 17, 24, 140),
                4.0f);
        }

        if (is_selected) {
            const float pad = 11.0f * viewport.zoom;
            dl->AddRect(
                ImVec2(min_x - pad, min_y - pad),
                ImVec2(max_x + pad, max_y + pad),
                colors::kAccent,
                6.0f,
                0,
                2.0f);
        }

        if (pts.size() == 2) {
            dl->AddLine(pts[0], pts[1], IM_COL32(204, 210, 222, 255), 2.4f * viewport.zoom);
            const float dx = pts[1].x - pts[0].x;
            const float dy = pts[1].y - pts[0].y;
            const float len = std::max(1.0f, std::hypot(dx, dy));
            const float ux = dx / len;
            const float uy = dy / len;
            const float nx = -uy;
            const float ny = ux;
            const float half_body = std::min(len * 0.36f, cell_pitch * 0.78f);

            if (comp.type == "R") {
                const ImVec2 b0(cx - ux * half_body, cy - uy * half_body);
                const ImVec2 b1(cx + ux * half_body, cy + uy * half_body);
                dl->AddLine(b0, b1, IM_COL32(216, 178, 126, 255), 11.5f * viewport.zoom);
                double ohms = 10000.0;
                (void)layout::parse_engineering_value(comp.value_label, ohms);
                const auto bands = resistor_color_bands(ohms);
                const float frac[4] = {-0.62f, -0.26f, 0.10f, 0.58f};
                const float bw = 4.8f * viewport.zoom;
                for (int bi = 0; bi < 4; ++bi) {
                    const ImVec2 bc(cx + ux * (half_body * frac[bi]), cy + uy * (half_body * frac[bi]));
                    dl->AddLine(
                        ImVec2(bc.x - nx * bw, bc.y - ny * bw),
                        ImVec2(bc.x + nx * bw, bc.y + ny * bw),
                        bands[bi],
                        2.8f * viewport.zoom);
                }
            } else if (comp.type == "C") {
                const std::string fp = infer_footprint("C", comp.value_label);
                if (fp == "CERAMIC") {
                    dl->AddCircleFilled(ImVec2(cx, cy), 8.5f * viewport.zoom, IM_COL32(232, 176, 52, 255), 18);
                    dl->AddCircle(ImVec2(cx, cy), 8.5f * viewport.zoom, IM_COL32(150, 108, 22, 255), 18, 1.4f);
                } else if (fp == "ELECTROLYTIC") {
                    dl->AddCircleFilled(ImVec2(cx, cy), 9.5f * viewport.zoom, IM_COL32(34, 42, 62, 255), 20);
                    dl->AddCircleFilled(
                        ImVec2(cx + ux * 4.0f * viewport.zoom, cy + uy * 4.0f * viewport.zoom),
                        3.2f * viewport.zoom,
                        IM_COL32(220, 228, 240, 235),
                        10);
                    dl->AddCircle(ImVec2(cx, cy), 9.5f * viewport.zoom, IM_COL32(115, 130, 160, 255), 20, 1.4f);
                } else {
                    const ImVec2 b0(cx - ux * half_body * 0.85f, cy - uy * half_body * 0.85f);
                    const ImVec2 b1(cx + ux * half_body * 0.85f, cy + uy * half_body * 0.85f);
                    dl->AddLine(b0, b1, IM_COL32(198, 46, 46, 255), 12.5f * viewport.zoom);
                }
            } else if (comp.type == "Diode") {
                const std::string fp = infer_footprint("Diode", comp.value_label);
                if (fp == "LED-5MM") {
                    dl->AddCircleFilled(ImVec2(cx, cy), 8.5f * viewport.zoom, IM_COL32(235, 52, 52, 235), 18);
                    dl->AddCircle(ImVec2(cx, cy), 8.5f * viewport.zoom, IM_COL32(255, 160, 160, 220), 18, 1.4f);
                } else {
                    const ImVec2 b0(cx - ux * half_body, cy - uy * half_body);
                    const ImVec2 b1(cx + ux * half_body, cy + uy * half_body);
                    const ImU32 body = (fp == "DO-7") ? IM_COL32(196, 138, 72, 240) : IM_COL32(38, 42, 50, 255);
                    dl->AddLine(b0, b1, body, 10.5f * viewport.zoom);
                    const ImVec2 band0(cx + ux * (half_body * 0.50f), cy + uy * (half_body * 0.50f));
                    const ImVec2 band1(cx + ux * (half_body * 0.85f), cy + uy * (half_body * 0.85f));
                    dl->AddLine(band0, band1, IM_COL32(230, 236, 244, 255), 10.5f * viewport.zoom);
                }
            }
        } else {
            if (comp.type == "OpAmp" || comp.type == "IC") {
                // Realistic black DIP-8 package straddling the breadboard trench (1-4 bottom, 8-5 top)
                ImVec2 b0{}, b1{};
                if (board.type() == layout::BoardType::Breadboard && !comp.pins.empty()) {
                    // Find base column of the 4-column DIP-8 footprint
                    int min_col = 100000;
                    int max_col = -100000;
                    for (const auto& pin : comp.pins) {
                        min_col = std::min(min_col, pin.pos.col);
                        max_col = std::max(max_col, pin.pos.col);
                    }
                    const int span_end = std::max(max_col, min_col + 3);
                    const ImVec2 tl = grid_to_screen(board_origin, {min_col, 6}, board.type(), cell_pitch);
                    const ImVec2 br = grid_to_screen(board_origin, {span_end, 7}, board.type(), cell_pitch);
                    b0 = ImVec2(tl.x - cell_pitch * 0.22f, tl.y + cell_pitch * 0.24f);
                    b1 = ImVec2(br.x + cell_pitch * 0.22f, br.y - cell_pitch * 0.24f);
                    // Draw all 8 metallic DIP-8 legs (pins 1-4 bottom row 7, pins 8-5 top row 6)
                    for (int k = 0; k < 4; ++k) {
                        const ImVec2 p_top = grid_to_screen(board_origin, {min_col + k, 6}, board.type(), cell_pitch);
                        const ImVec2 p_bot = grid_to_screen(board_origin, {min_col + k, 7}, board.type(), cell_pitch);
                        dl->AddLine(p_top, ImVec2(p_top.x, b0.y), IM_COL32(198, 206, 220, 255), 3.2f * viewport.zoom);
                        dl->AddLine(p_bot, ImVec2(p_bot.x, b1.y), IM_COL32(198, 206, 220, 255), 3.2f * viewport.zoom);
                    }
                    cx = 0.5f * (b0.x + b1.x);
                    cy = 0.5f * (b0.y + b1.y);
                    min_y = std::min(min_y, tl.y);
                    max_y = std::max(max_y, br.y);
                } else if (board.type() == layout::BoardType::Stripboard && !comp.pins.empty()) {
                    // Check if DIP-8 spans 3 columns horizontally (vertical Vero DIP-8: pins 1-4 left, 8-5 right)
                    int min_col = 100000, max_col = -100000, min_row = 100000, max_row = -100000;
                    for (const auto& pin : comp.pins) {
                        min_col = std::min(min_col, pin.pos.col);
                        max_col = std::max(max_col, pin.pos.col);
                        min_row = std::min(min_row, pin.pos.row);
                        max_row = std::max(max_row, pin.pos.row);
                    }
                    if (max_col - min_col >= 2 && max_row - min_row <= 4) {
                        const int r_end = std::max(max_row, min_row + 3);
                        const ImVec2 tl = grid_to_screen(board_origin, {min_col, min_row}, board.type(), cell_pitch);
                        const ImVec2 br = grid_to_screen(board_origin, {max_col, r_end}, board.type(), cell_pitch);
                        b0 = ImVec2(tl.x + cell_pitch * 0.30f, tl.y - cell_pitch * 0.22f);
                        b1 = ImVec2(br.x - cell_pitch * 0.30f, br.y + cell_pitch * 0.22f);
                        for (int dr = 0; dr < 4; ++dr) {
                            const ImVec2 pl = grid_to_screen(board_origin, {min_col, min_row + dr}, board.type(), cell_pitch);
                            const ImVec2 pr = grid_to_screen(board_origin, {max_col, min_row + dr}, board.type(), cell_pitch);
                            dl->AddLine(pl, ImVec2(b0.x, pl.y), IM_COL32(198, 206, 220, 255), 3.2f * viewport.zoom);
                            dl->AddLine(pr, ImVec2(b1.x, pr.y), IM_COL32(198, 206, 220, 255), 3.2f * viewport.zoom);
                        }
                        cx = 0.5f * (b0.x + b1.x);
                        cy = 0.5f * (b0.y + b1.y);
                        min_y = std::min(min_y, b0.y);
                        max_y = std::max(max_y, b1.y);
                    } else {
                        const float pad_x = 22.0f * viewport.zoom;
                        const float pad_y = 14.0f * viewport.zoom;
                        b0 = ImVec2(cx - pad_x, cy - pad_y);
                        b1 = ImVec2(cx + pad_x, cy + pad_y);
                        for (const auto& pt : pts) {
                            dl->AddLine(pt, ImVec2(std::clamp(pt.x, b0.x, b1.x), std::clamp(pt.y, b0.y, b1.y)),
                                        IM_COL32(204, 210, 222, 255), 3.4f * viewport.zoom);
                        }
                    }
                } else {
                    const float pad_x = (pts.size() >= 6) ? (4.0f * viewport.zoom) : (22.0f * viewport.zoom);
                    const float pad_y = (pts.size() >= 6) ? (3.0f * viewport.zoom) : (14.0f * viewport.zoom);
                    b0 = ImVec2(
                        (pts.size() >= 6) ? (min_x - pad_x) : (cx - pad_x),
                        (pts.size() >= 6) ? (min_y + pad_y) : (cy - pad_y));
                    b1 = ImVec2(
                        (pts.size() >= 6) ? (max_x + pad_x) : (cx + pad_x),
                        (pts.size() >= 6) ? (max_y - pad_y) : (cy + pad_y));
                    for (const auto& pt : pts) {
                        dl->AddLine(pt, ImVec2(std::clamp(pt.x, b0.x, b1.x), std::clamp(pt.y, b0.y, b1.y)),
                                    IM_COL32(204, 210, 222, 255), 3.4f * viewport.zoom);
                    }
                }

                dl->AddRectFilled(b0, b1, IM_COL32(22, 24, 30, 255), 3.0f);
                dl->AddRect(b0, b1, IM_COL32(95, 102, 118, 255), 3.0f, 0, 1.5f);
                // Semicircular orientation notch on left edge + Pin 1 white dot
                dl->AddCircleFilled(ImVec2(b0.x + 1.5f, (b0.y + b1.y) * 0.5f), 4.5f * viewport.zoom, IM_COL32(62, 68, 82, 255), 12);
                dl->AddCircleFilled(ImVec2(b0.x + 7.0f * viewport.zoom, b1.y - 5.0f * viewport.zoom), 2.4f * viewport.zoom, IM_COL32(235, 240, 248, 255), 10);

                // Model silkscreen laser marking centered on the chip
                const std::string& marking = comp.value_label.empty() ? comp.id : comp.value_label;
                const ImVec2 ms = ImGui::CalcTextSize(marking.c_str());
                dl->AddText(
                    ImVec2((b0.x + b1.x - ms.x) * 0.5f, (b0.y + b1.y - ms.y) * 0.5f),
                    IM_COL32(210, 214, 224, 235),
                    marking.c_str());
            } else {
                // For 3-pin Pot / BJT / JFET on straight 1-2-3 breadboard pins, offset body cleanly above the pins
                float body_cx = cx;
                float body_cy = cy;
                const bool straight_row = (pts.size() == 3 && std::fabs(max_y - min_y) < 4.0f);
                if (straight_row) {
                    body_cy = cy - ((comp.type == "Pot") ? (18.0f * viewport.zoom) : (13.0f * viewport.zoom));
                }
                for (const auto& pt : pts) {
                    dl->AddLine(pt, ImVec2(body_cx, body_cy), IM_COL32(190, 198, 212, 235), 2.2f * viewport.zoom);
                }
                if (comp.type == "Pot") {
                    dl->AddCircleFilled(ImVec2(body_cx, body_cy), 14.5f * viewport.zoom, IM_COL32(36, 122, 148, 255), 24);
                    dl->AddCircle(ImVec2(body_cx, body_cy), 14.5f * viewport.zoom, IM_COL32(126, 218, 238, 255), 24, 1.6f);
                    dl->AddLine(ImVec2(body_cx, body_cy), ImVec2(body_cx + 7.0f * viewport.zoom, body_cy - 7.0f * viewport.zoom), IM_COL32(245, 248, 255, 255), 2.2f);
                } else if (comp.type == "Triode") {
                    // Glowing amber vacuum tube socket body
                    dl->AddCircleFilled(ImVec2(body_cx, body_cy), 15.5f * viewport.zoom, IM_COL32(42, 32, 24, 245), 24);
                    dl->AddCircleFilled(ImVec2(body_cx, body_cy), 9.0f * viewport.zoom, IM_COL32(245, 158, 11, 145), 20);
                    dl->AddCircle(ImVec2(body_cx, body_cy), 15.5f * viewport.zoom, IM_COL32(251, 191, 36, 235), 24, 1.8f);
                } else {
                    // TO-92 BJT / JFET D-shaped body
                    dl->AddCircleFilled(ImVec2(body_cx, body_cy), 10.5f * viewport.zoom, IM_COL32(30, 34, 42, 255), 18);
                    dl->AddCircle(ImVec2(body_cx, body_cy), 10.5f * viewport.zoom, IM_COL32(115, 124, 140, 255), 18, 1.5f);
                }
                cy = body_cy;
                min_y = std::min(min_y, body_cy - 14.0f * viewport.zoom);
            }
        }

        // Pin solder dots
        for (const auto& pin : comp.pins) {
            const ImVec2 pt = grid_to_screen(board_origin, pin.pos, board.type(), cell_pitch);
            const int idx = board.in_bounds(pin.pos) ? board.hole_index(pin.pos) : -1;
            const ImU32 pin_col = is_hole_highlighted(idx) ? IM_COL32(125, 235, 255, 255) : IM_COL32(235, 238, 245, 255);
            dl->AddCircleFilled(pt, 3.6f * viewport.zoom, pin_col, 10);
        }

        if (viewport.show_labels) {
            const std::string tag = show_full_values
                                        ? (comp.id + " " + format_value_label(comp.type, comp.value_label))
                                        : comp.id;
            pending_labels.push_back(PendingLabel{
                .text = tag,
                .anchor = ImVec2(cx, cy),
                .min_y = min_y,
                .max_y = max_y,
                .is_selected = is_selected,
            });
        }
    }

    // 11b. Non-overlapping component label pass (prevents pill pile-ups!)
    for (const auto& lbl : pending_labels) {
        const ImVec2 ts = ImGui::CalcTextSize(lbl.text.c_str());
        const float pw = ts.x + 8.0f;
        const float ph = ts.y + 3.0f;
        const float step_y = ph + 3.0f;

        const ImVec2 candidates[] = {
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.min_y - ph - 4.0f),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.max_y + 4.0f),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.anchor.y - ph * 0.5f),
            ImVec2(lbl.anchor.x + 12.0f * viewport.zoom, lbl.anchor.y - ph * 0.5f),
            ImVec2(lbl.anchor.x - pw - 12.0f * viewport.zoom, lbl.anchor.y - ph * 0.5f),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.min_y - ph - 4.0f - step_y),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.max_y + 4.0f + step_y),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.min_y - ph - 4.0f - 2.0f * step_y),
            ImVec2(lbl.anchor.x - pw * 0.5f, lbl.max_y + 4.0f + 2.0f * step_y),
        };

        ImVec4 chosen(candidates[0].x, candidates[0].y, candidates[0].x + pw, candidates[0].y + ph);
        bool placed_clean = false;
        for (const auto& cpos : candidates) {
            const ImVec4 cand(cpos.x, cpos.y, cpos.x + pw, cpos.y + ph);
            bool hit = false;
            for (const auto& existing : placed_label_rects) {
                if (rects_overlap(cand, existing)) {
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                chosen = cand;
                placed_clean = true;
                break;
            }
        }
        (void)placed_clean;
        placed_label_rects.push_back(chosen);

        const ImVec2 pill_center(0.5f * (chosen.x + chosen.z), 0.5f * (chosen.y + chosen.w));
        if (std::hypot(pill_center.x - lbl.anchor.x, pill_center.y - lbl.anchor.y) > 22.0f * viewport.zoom) {
            dl->AddLine(lbl.anchor, pill_center, IM_COL32(148, 163, 184, 140), 1.0f);
        }
        const ImU32 bg = lbl.is_selected ? IM_COL32(62, 64, 165, 240) : IM_COL32(15, 17, 24, 232);
        const ImU32 brd = lbl.is_selected ? colors::kAccent : IM_COL32(72, 78, 96, 200);
        dl->AddRectFilled(ImVec2(chosen.x, chosen.y), ImVec2(chosen.z, chosen.w), bg, 4.0f);
        dl->AddRect(ImVec2(chosen.x, chosen.y), ImVec2(chosen.z, chosen.w), brd, 4.0f, 0, 1.0f);
        dl->AddText(ImVec2(chosen.x + 4.0f, chosen.y + 1.5f), colors::kTextPrimary, lbl.text.c_str());
    }

    dl->PopClipRect();

    // 12. Hover tooltip showing pin info + connected pins on highlighted electrical node(s)
    if (!hovered_islands.empty() || !hovered_pin_tooltip.empty()) {
        std::set<std::string> connected_pins;
        if (has_val_maps) {
            for (const auto& comp : board.components()) {
                for (const auto& pin : comp.pins) {
                    if (board.in_bounds(pin.pos)) {
                        const int idx = board.hole_index(pin.pos);
                        if (hovered_islands.contains(validation.hole_island_id[static_cast<std::size_t>(idx)])) {
                            connected_pins.insert(comp.id + "." + pin.pin_name);
                        }
                    }
                }
            }
            for (const auto& term : board.terminals()) {
                if (board.in_bounds(term.pos)) {
                    const int idx = board.hole_index(term.pos);
                    if (hovered_islands.contains(validation.hole_island_id[static_cast<std::size_t>(idx)])) {
                        connected_pins.insert("EXT:" + term.net_name);
                    }
                }
            }
        }

        ImGui::BeginTooltip();
        if (!hovered_object_desc.empty()) {
            ImGui::TextUnformatted(hovered_object_desc.c_str());
        }
        if (!hovered_pin_tooltip.empty()) {
            ImGui::TextColored(ImVec4(0.55f, 0.65f, 1.0f, 1.0f), "%s", hovered_pin_tooltip.c_str());
        }
        if (!connected_pins.empty()) {
            std::string list;
            for (const auto& p : connected_pins) {
                if (!list.empty()) list += ", ";
                list += p;
            }
            ImGui::TextDisabled("Connected: %s", list.c_str());
        }
        ImGui::EndTooltip();
    }

    return edit;
}

layout::LayoutNetlist make_sample_layout_netlist() {
    layout::LayoutNetlist net;
    net.name = "Sample Diode Clipper";
    net.external_nets = {"in", "out", "0"};
    net.components = {
        {"R1", "R", "10k", {{"a", "in"}, {"b", "n_clip"}}},
        {"D1", "Diode", "1N4148", {{"anode", "n_clip"}, {"cathode", "0"}}},
        {"D2", "Diode", "1N4148", {{"anode", "0"}, {"cathode", "n_clip"}}},
        {"C1", "C", "1nF", {{"a", "n_clip"}, {"b", "0"}}},
        {"VR1", "Pot", "50k", {{"cw", "n_clip"}, {"wiper", "out"}, {"ccw", "0"}}},
    };
    return net;
}

layout::Board make_sample_stripboard_layout() {
    layout::Board b = layout::Board::create_stripboard(14, 6);
    b.add_track_cut({5, 0});
    b.add_terminal({"in", {1, 0}});
    b.add_terminal({"out", {12, 0}});
    b.add_terminal({"0", {1, 4}});

    b.add_component({"R1", "R", "10k", {{"a", "in", {3, 0}}, {"b", "n_clip", {3, 2}}}});
    b.add_component({"D1", "Diode", "1N4148", {{"anode", "n_clip", {5, 2}}, {"cathode", "0", {5, 4}}}});
    b.add_component({"D2", "Diode", "1N4148", {{"anode", "0", {7, 4}}, {"cathode", "n_clip", {7, 2}}}});
    b.add_component({"C1", "C", "1nF", {{"a", "n_clip", {9, 2}}, {"b", "0", {9, 4}}}});
    b.add_component({"VR1", "Pot", "50k", {{"cw", "n_clip", {11, 2}}, {"wiper", "out", {10, 0}}, {"ccw", "0", {11, 4}}}});
    return b;
}

layout::Board make_sample_breadboard_layout() {
    layout::Board b = layout::Board::create_breadboard(22);
    b.add_terminal({"in", {4, 2}});
    b.add_terminal({"out", {15, 2}});
    b.add_terminal({"0", {2, 1}});
    b.add_jumper({9, 6}, {9, 7});
    b.add_jumper({2, 13}, {1, 1});

    b.add_component({"R1", "R", "10k", {{"a", "in", {4, 4}}, {"b", "n_clip", {9, 4}}}});
    b.add_component({"D1", "Diode", "1N4148", {{"anode", "n_clip", {9, 3}}, {"cathode", "0", {9, 1}}}});
    b.add_component({"D2", "Diode", "1N4148", {{"anode", "0", {11, 1}}, {"cathode", "n_clip", {9, 2}}}});
    b.add_component({"C1", "C", "1nF", {{"a", "n_clip", {9, 8}}, {"b", "0", {9, 13}}}});
    b.add_component({"VR1", "Pot", "50k", {{"cw", "n_clip", {9, 5}}, {"wiper", "out", {15, 5}}, {"ccw", "0", {15, 1}}}});
    return b;
}

} // namespace tonegrid::ui
