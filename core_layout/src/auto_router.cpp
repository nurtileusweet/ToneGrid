#include "tonegrid/layout/auto_router.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace tonegrid::layout {

namespace {

bool is_ground_net(const std::string& net) {
    return net == "0" || net == "GND" || net == "gnd";
}

bool is_vcc_net(const std::string& net) {
    return net == "vcc" || net == "VCC" || net == "V+" || net == "v+";
}

LayoutMetrics evaluate_board_metrics(const Board& board) {
    LayoutMetrics m{};
    int min_c = std::numeric_limits<int>::max();
    int max_c = std::numeric_limits<int>::min();
    int min_r = std::numeric_limits<int>::max();
    int max_r = std::numeric_limits<int>::min();

    auto touch = [&](GridPos p) {
        min_c = std::min(min_c, p.col);
        max_c = std::max(max_c, p.col);
        min_r = std::min(min_r, p.row);
        max_r = std::max(max_r, p.row);
    };

    for (const auto& c : board.components()) {
        for (const auto& p : c.pins) {
            touch(p.pos);
        }
        int comp_span = 0;
        for (std::size_t i = 0; i < c.pins.size(); ++i) {
            for (std::size_t j = i + 1; j < c.pins.size(); ++j) {
                const int d = std::abs(c.pins[i].pos.col - c.pins[j].pos.col) +
                              std::abs(c.pins[i].pos.row - c.pins[j].pos.row);
                comp_span = std::max(comp_span, d);
            }
        }
        m.total_leg_span += comp_span;
        m.max_leg_span = std::max(m.max_leg_span, comp_span);
    }
    for (const auto& j : board.jumpers()) {
        touch(j.a);
        touch(j.b);
    }
    for (const auto& t : board.terminals()) {
        touch(t.pos);
    }

    if (min_c <= max_c && min_r <= max_r) {
        m.used_columns = max_c - min_c + 1;
        m.used_rows = max_r - min_r + 1;
    }
    m.board_area = m.used_columns * m.used_rows;
    m.track_cuts = static_cast<int>(board.track_cuts().size());
    m.jumpers = static_cast<int>(board.jumpers().size());

    // Multi-objective penalty: penalize jumpers, long legs, track cuts, and board area.
    m.penalty_score = 3.0 * static_cast<double>(m.total_leg_span) +
                      10.0 * static_cast<double>(m.max_leg_span) +
                      25.0 * static_cast<double>(m.jumpers) +
                      8.0 * static_cast<double>(m.track_cuts) +
                      1.2 * static_cast<double>(m.board_area);
    return m;
}

std::vector<std::string> collect_all_nets(const LayoutNetlist& netlist) {
    std::vector<std::string> nets;
    std::unordered_set<std::string> seen;
    auto add = [&](const std::string& n) {
        if (!n.empty() && seen.insert(n).second) {
            nets.push_back(n);
        }
    };
    for (const auto& e : netlist.external_nets) add(e);
    for (const auto& c : netlist.components) {
        for (const auto& p : c.pins) add(p.net_name);
    }
    return nets;
}

// Evaluates row-order cost for Stripboard SA (minimizes vertical lead spans across components).
double stripboard_row_cost(
    const LayoutNetlist& netlist,
    const std::unordered_map<std::string, int>& net_to_row) {
    double cost = 0.0;
    for (const auto& comp : netlist.components) {
        int r_min = std::numeric_limits<int>::max();
        int r_max = std::numeric_limits<int>::min();
        for (const auto& p : comp.pins) {
            const int r = net_to_row.at(p.net_name);
            r_min = std::min(r_min, r);
            r_max = std::max(r_max, r);
        }
        const int span = r_max - r_min;
        cost += static_cast<double>(span) + 0.35 * static_cast<double>(span * span);
    }
    return cost;
}

// Helper: canonical DIP-8 pin placement on Stripboard (4 rows x 4 cols:
//   Left  col (side=0, dc=0): Pin 1 (dr=0), Pin 2 (dr=1), Pin 3 (dr=2), Pin 4 (dr=3)
//   Right col (side=1, dc=3): Pin 8 (dr=0), Pin 7 (dr=1), Pin 6 (dr=2), Pin 5 (dr=3)
std::pair<int, int> dip8_stripboard_side_row(
    const std::string& comp_id,
    const std::string& value_label,
    const std::string& pin_name,
    std::size_t pin_idx) {
    if (pin_name == "1") return {0, 0};
    if (pin_name == "2") return {0, 1};
    if (pin_name == "3") return {0, 2};
    if (pin_name == "4") return {0, 3};
    if (pin_name == "5") return {1, 3};
    if (pin_name == "6") return {1, 2};
    if (pin_name == "7") return {1, 1};
    if (pin_name == "8") return {1, 0};

    std::string model = value_label;
    for (char& ch : model) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    const bool is_lm386 = (model.find("386") != std::string::npos);
    const bool is_single = (model.find("741") != std::string::npos ||
                            model.find("308") != std::string::npos ||
                            model.find("071") != std::string::npos);
    const bool is_ch_b = (!comp_id.empty() && (comp_id.back() == 'B' || comp_id.back() == 'b'));

    if (is_lm386) {
        if (pin_name == "in_neg") return {0, 1}; // Pin 2
        if (pin_name == "in_pos") return {0, 2}; // Pin 3
        if (pin_name == "out")    return {1, 3}; // Pin 5
    } else if (is_single) {
        if (pin_name == "in_neg") return {0, 1}; // Pin 2
        if (pin_name == "in_pos") return {0, 2}; // Pin 3
        if (pin_name == "out")    return {1, 2}; // Pin 6
    } else if (is_ch_b) {
        if (pin_name == "in_pos") return {1, 3}; // Pin 5
        if (pin_name == "in_neg") return {1, 2}; // Pin 6
        if (pin_name == "out")    return {1, 1}; // Pin 7
    } else {
        if (pin_name == "out")    return {0, 0}; // Pin 1
        if (pin_name == "in_neg") return {0, 1}; // Pin 2
        if (pin_name == "in_pos") return {0, 2}; // Pin 3
    }
    if (pin_idx < 4) return {0, static_cast<int>(pin_idx)};
    return {1, std::max(0, 7 - static_cast<int>(pin_idx))};
}

// Builds a real Vero/Stripboard layout with true 4x4 DIP-8 IC sockets (pins 1-4 left, 8-5 right,
// track cuts right underneath the chip) + 2D vertical column-stacking for compact 1590B/1590BB size!
bool build_stripboard_real_dip8(
    const LayoutNetlist& netlist,
    int col_spacing,
    int min_columns,
    int min_rows,
    const std::string& label,
    LayoutCandidate& out_candidate) {
    auto canonical_net = [](const std::string& n) -> std::string {
        if (is_ground_net(n)) return "0";
        if (is_vcc_net(n)) return "vcc";
        return n;
    };

    std::vector<std::size_t> ic_indices;
    for (std::size_t i = 0; i < netlist.components.size(); ++i) {
        const auto& c = netlist.components[i];
        if (c.type == "OpAmp" || c.type == "IC") {
            ic_indices.push_back(i);
        }
    }
    if (ic_indices.empty()) return false;

    const int ic_rows = static_cast<int>(ic_indices.size()) * 4;
    const int c_ic_left = 7;              // Cols 1..6 = left of IC; Col 7 = Pins 1..4
    const int c_ic_cut = c_ic_left + 1;   // Col 8 = track cuts under DIP-8
    const int c_ic_right = c_ic_left + 3; // Col 10 = Pins 8..5; Cols 11..end = right of IC
    const int work_cols = std::max(38, static_cast<int>(netlist.components.size()) + 16);

    struct CopperSeg {
        int row = 0;
        int col_lo = 0;
        int col_hi = 0;
    };
    std::unordered_map<std::string, std::vector<CopperSeg>> net_segs;
    std::vector<GridPos> cuts;
    std::vector<PlacedComponent> placed_ics;

    // 1. Place each DIP-8 IC on 4 consecutive rows with track cuts separating left & right pins
    for (std::size_t k = 0; k < ic_indices.size(); ++k) {
        const auto& spec = netlist.components[ic_indices[k]];
        const int r0 = static_cast<int>(k) * 4;
        std::string left_net[4];
        std::string right_net[4];

        PlacedComponent pc{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
        for (std::size_t pi = 0; pi < spec.pins.size(); ++pi) {
            const auto [side, dr] = dip8_stripboard_side_row(spec.id, spec.value_label, spec.pins[pi].pin_name, pi);
            const int r = r0 + dr;
            const int col = (side == 0) ? c_ic_left : c_ic_right;
            const std::string cnet = canonical_net(spec.pins[pi].net_name);
            if (side == 0) left_net[dr] = cnet;
            else right_net[dr] = cnet;
            pc.pins.push_back({spec.pins[pi].pin_name, spec.pins[pi].net_name, {col, r}});
        }
        placed_ics.push_back(std::move(pc));

        for (int dr = 0; dr < 4; ++dr) {
            const int r = r0 + dr;
            if (!left_net[dr].empty() && left_net[dr] == right_net[dr]) {
                // Same net on opposite pins (e.g. GND on Pin 4 & Pin 5) -> no cut needed!
                net_segs[left_net[dr]].push_back({r, 0, work_cols - 1});
            } else {
                cuts.push_back({c_ic_cut, r});
                if (!left_net[dr].empty()) {
                    net_segs[left_net[dr]].push_back({r, 0, c_ic_left});
                }
                if (!right_net[dr].empty()) {
                    net_segs[right_net[dr]].push_back({r, c_ic_cut + 1, work_cols - 1});
                }
            }
        }
    }

    // 2. Allocate remaining non-IC nets onto rows below the IC block
    const auto all_nets = collect_all_nets(netlist);
    int total_rows = ic_rows;
    for (const auto& raw_n : all_nets) {
        const std::string cnet = canonical_net(raw_n);
        if (!net_segs.contains(cnet)) {
            net_segs[cnet].push_back({total_rows, 0, work_cols - 1});
            ++total_rows;
        }
    }
    total_rows = std::max(total_rows, min_rows);

    // 2D hole occupancy & vertical interval tracking
    std::vector<std::vector<bool>> hole_used(
        static_cast<std::size_t>(total_rows), std::vector<bool>(static_cast<std::size_t>(work_cols), false));
    std::unordered_map<int, std::vector<std::pair<int, int>>> col_intervals;
    auto occupy_iv = [&](int col, int r_lo, int r_hi) {
        col_intervals[col].push_back({r_lo, r_hi});
    };
    auto iv_free = [&](int col, int r_lo, int r_hi) -> bool {
        auto it = col_intervals.find(col);
        if (it == col_intervals.end()) return true;
        for (const auto& [a, b] : it->second) {
            if (!(r_hi < a || r_lo > b)) return false;
        }
        return true;
    };

    // Reserve IC body footprint (cols c_ic_left .. c_ic_right on rows 0..ic_rows-1) and cuts
    for (int c = c_ic_left; c <= c_ic_right; ++c) {
        occupy_iv(c, 0, ic_rows - 1);
        for (int r = 0; r < ic_rows; ++r) {
            hole_used[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = true;
        }
    }
    for (const auto& cut : cuts) {
        hole_used[static_cast<std::size_t>(cut.row)][static_cast<std::size_t>(cut.col)] = true;
    }

    // 3. Bridge any net that owns 2+ separate IC segments via vertical jumpers
    std::vector<Jumper> jumpers;
    for (const auto& [cnet, segs] : net_segs) {
        if (segs.size() < 2) continue;
        const auto& base = segs[0];
        for (std::size_t s = 1; s < segs.size(); ++s) {
            const auto& seg = segs[s];
            const int lo = std::max(1, std::max(base.col_lo, seg.col_lo));
            const int hi = std::min(work_cols - 2, std::min(base.col_hi, seg.col_hi));
            // Prefer a jumper column right next to the DIP-8 IC (never at the far right edge work_cols-2!)
            int jcol = -1;
            const int target_c = (lo > c_ic_cut) ? (c_ic_right + 1) : (c_ic_left - 1);
            int best_d = std::numeric_limits<int>::max();
            for (int c = lo; c <= hi; ++c) {
                if (c >= c_ic_left && c <= c_ic_right) continue;
                if (!hole_used[static_cast<std::size_t>(base.row)][static_cast<std::size_t>(c)] &&
                    !hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(c)]) {
                    const int d = std::abs(c - target_c);
                    if (d < best_d) {
                        best_d = d;
                        jcol = c;
                    }
                }
            }
            if (jcol >= 0) {
                hole_used[static_cast<std::size_t>(base.row)][static_cast<std::size_t>(jcol)] = true;
                hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(jcol)] = true;
                occupy_iv(jcol, std::min(base.row, seg.row), std::max(base.row, seg.row));
                jumpers.push_back({{jcol, base.row}, {jcol, seg.row}});
            } else {
                // Opposite sides of IC cut: diagonal jumper from closest free hole of each segment
                int ca = -1, cb = -1;
                for (int c = std::min(work_cols - 2, base.col_hi); c >= std::max(1, base.col_lo); --c) {
                    if (!hole_used[static_cast<std::size_t>(base.row)][static_cast<std::size_t>(c)]) { ca = c; break; }
                }
                for (int c = std::max(1, seg.col_lo); c <= std::min(work_cols - 2, seg.col_hi); ++c) {
                    if (!hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(c)]) { cb = c; break; }
                }
                if (ca < 0 || cb < 0) return false;
                hole_used[static_cast<std::size_t>(base.row)][static_cast<std::size_t>(ca)] = true;
                hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(cb)] = true;
                jumpers.push_back({{ca, base.row}, {cb, seg.row}});
            }
        }
    }

    // 4. Order non-IC components and pack them tightly using 2D vertical column-stacking!
    std::vector<PlacedComponent> placed_others;
    const int step_c = std::max(1, col_spacing);
    for (std::size_t idx = 0; idx < netlist.components.size(); ++idx) {
        const auto& spec = netlist.components[idx];
        if (spec.type == "OpAmp" || spec.type == "IC") continue;

        // Try to place all pins of `spec` in a single column (or 2 adjacent cols if duplicate row)
        int best_col = -1;
        std::vector<GridPos> chosen_pins;

        // Build preferred column search order: left of IC (6..2) if touching left-only net, else compact from left to right
        bool prefers_left = false;
        bool prefers_right = false;
        for (const auto& p : spec.pins) {
            const auto& segs = net_segs[canonical_net(p.net_name)];
            if (segs.size() == 1 && segs[0].col_hi <= c_ic_left) prefers_left = true;
            if (segs.size() == 1 && segs[0].col_lo > c_ic_cut) prefers_right = true;
        }

        std::vector<int> candidate_cols;
        if (prefers_left && !prefers_right) {
            for (int c = c_ic_left - 1; c >= 1; c -= step_c) candidate_cols.push_back(c);
        } else if (prefers_right && !prefers_left) {
            for (int c = c_ic_right + 1; c < work_cols - 2; c += step_c) candidate_cols.push_back(c);
        } else {
            for (int c = c_ic_right + 1; c < work_cols - 2; c += step_c) candidate_cols.push_back(c);
            for (int c = c_ic_left - 1; c >= 1; c -= step_c) candidate_cols.push_back(c);
        }

        for (int c : candidate_cols) {
            std::unordered_map<int, int> dup_row;
            std::vector<GridPos> trial;
            int r_lo = std::numeric_limits<int>::max();
            int r_hi = std::numeric_limits<int>::min();
            bool ok = true;
            for (const auto& p : spec.pins) {
                const auto& segs = net_segs[canonical_net(p.net_name)];
                int matched_row = -1;
                for (const auto& seg : segs) {
                    const int dc = dup_row[seg.row];
                    const int pc_col = c + dc;
                    if (pc_col >= seg.col_lo && pc_col <= seg.col_hi &&
                        pc_col >= 1 && pc_col < work_cols - 1 &&
                        !hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(pc_col)]) {
                        matched_row = seg.row;
                        dup_row[seg.row] = dc + 1;
                        trial.push_back({pc_col, matched_row});
                        r_lo = std::min(r_lo, matched_row);
                        r_hi = std::max(r_hi, matched_row);
                        break;
                    }
                }
                if (matched_row < 0) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                int max_w = 1;
                for (const auto& tp : trial) max_w = std::max(max_w, tp.col - c + 1);
                for (int w = 0; w < max_w; ++w) {
                    if (!iv_free(c + w, r_lo, r_hi)) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    best_col = c;
                    chosen_pins = std::move(trial);
                    for (int w = 0; w < max_w; ++w) occupy_iv(c + w, r_lo, r_hi);
                    break;
                }
            }
        }

        // Cross-IC fallback: pin A on left-only IC segment and pin B on right-only IC segment -> bridge cleanly!
        if (best_col < 0) {
            chosen_pins.clear();
            for (const auto& p : spec.pins) {
                const auto& segs = net_segs[canonical_net(p.net_name)];
                bool found = false;
                for (const auto& seg : segs) {
                    const bool scan_from_right = (seg.col_hi <= c_ic_left);
                    for (int c = (scan_from_right ? std::min(work_cols - 2, seg.col_hi) : std::max(1, seg.col_lo));
                         scan_from_right ? (c >= std::max(1, seg.col_lo)) : (c <= std::min(work_cols - 2, seg.col_hi));
                         c += (scan_from_right ? -1 : 1)) {
                        if (!hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(c)]) {
                            chosen_pins.push_back({c, seg.row});
                            hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(c)] = true;
                            found = true;
                            break;
                        }
                    }
                    if (found) break;
                }
                if (!found) return false;
            }
        } else {
            for (const auto& hp : chosen_pins) {
                hole_used[static_cast<std::size_t>(hp.row)][static_cast<std::size_t>(hp.col)] = true;
            }
        }

        PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
        for (std::size_t pi = 0; pi < spec.pins.size(); ++pi) {
            placed.pins.push_back({spec.pins[pi].pin_name, spec.pins[pi].net_name, chosen_pins[pi]});
        }
        placed_others.push_back(std::move(placed));
    }

    // 5. Place external terminals right next to the actual component bounding box (zero wasted columns!)
    int core_min_c = work_cols, core_max_c = 0;
    for (const auto& ic : placed_ics) for (const auto& p : ic.pins) { core_min_c = std::min(core_min_c, p.pos.col); core_max_c = std::max(core_max_c, p.pos.col); }
    for (const auto& co : placed_others) for (const auto& p : co.pins) { core_min_c = std::min(core_min_c, p.pos.col); core_max_c = std::max(core_max_c, p.pos.col); }
    for (const auto& j : jumpers) { core_min_c = std::min({core_min_c, j.a.col, j.b.col}); core_max_c = std::max({core_max_c, j.a.col, j.b.col}); }
    for (const auto& cut : cuts) { core_min_c = std::min(core_min_c, cut.col); core_max_c = std::max(core_max_c, cut.col); }

    std::vector<ExternalTerminal> terms;
    for (const auto& ext : netlist.external_nets) {
        const auto& segs = net_segs[canonical_net(ext)];
        if (segs.empty()) return false;
        const bool right_side = (ext == "out");
        const int target_c = right_side ? std::min(work_cols - 2, core_max_c + 1) : std::max(0, core_min_c - 1);
        int best_c = -1;
        int best_r = -1;
        int best_d = std::numeric_limits<int>::max();
        for (const auto& seg : segs) {
            for (int c = std::max(0, seg.col_lo); c <= std::min(work_cols - 2, seg.col_hi); ++c) {
                if (!hole_used[static_cast<std::size_t>(seg.row)][static_cast<std::size_t>(c)]) {
                    const int d = std::abs(c - target_c);
                    if (d < best_d) {
                        best_d = d;
                        best_c = c;
                        best_r = seg.row;
                    }
                }
            }
        }
        if (best_c < 0) return false;
        hole_used[static_cast<std::size_t>(best_r)][static_cast<std::size_t>(best_c)] = true;
        terms.push_back({ext, {best_c, best_r}});
    }

    // 6. Compress non-IC rows (r >= ic_rows) by merging non-overlapping left/right nets with track cuts!
    std::vector<int> row_remap(static_cast<std::size_t>(total_rows));
    std::iota(row_remap.begin(), row_remap.end(), 0);

    if (total_rows > ic_rows + 2) {
        std::vector<int> r_min_c(static_cast<std::size_t>(total_rows), work_cols);
        std::vector<int> r_max_c(static_cast<std::size_t>(total_rows), -1);
        std::vector<bool> r_keep_uncut(static_cast<std::size_t>(total_rows), false);
        auto mark_r = [&](int r, int c) {
            if (r >= 0 && r < total_rows) {
                r_min_c[static_cast<std::size_t>(r)] = std::min(r_min_c[static_cast<std::size_t>(r)], c);
                r_max_c[static_cast<std::size_t>(r)] = std::max(r_max_c[static_cast<std::size_t>(r)], c);
            }
        };
        for (const auto& co : placed_others) for (const auto& p : co.pins) mark_r(p.pos.row, p.pos.col);
        for (const auto& j : jumpers) { mark_r(j.a.row, j.a.col); mark_r(j.b.row, j.b.col); }
        for (const auto& t : terms) mark_r(t.pos.row, t.pos.col);
        for (const auto& [cnet, segs] : net_segs) {
            if (cnet == "0" || cnet == "vcc") {
                for (const auto& s : segs) {
                    if (s.row >= 0 && s.row < total_rows) r_keep_uncut[static_cast<std::size_t>(s.row)] = true;
                }
            }
        }

        struct NonIcSeg { int min_c; int max_c; bool uncut; };
        std::vector<std::vector<NonIcSeg>> packed_non_ic;

        for (int r = ic_rows; r < total_rows; ++r) {
            const int lo = r_min_c[static_cast<std::size_t>(r)];
            const int hi = r_max_c[static_cast<std::size_t>(r)];
            if (hi < lo) {
                // Completely unused row: map out
                row_remap[static_cast<std::size_t>(r)] = -1;
                continue;
            }
            const bool uncut = r_keep_uncut[static_cast<std::size_t>(r)];
            int target_pr = -1;
            if (!uncut) {
                for (std::size_t pr = 0; pr < packed_non_ic.size(); ++pr) {
                    bool fits = true;
                    for (const auto& seg : packed_non_ic[pr]) {
                        if (seg.uncut || !(hi + 2 <= seg.min_c || seg.max_c + 2 <= lo)) {
                            fits = false;
                            break;
                        }
                    }
                    if (fits) {
                        target_pr = static_cast<int>(pr);
                        break;
                    }
                }
            }
            if (target_pr >= 0) {
                row_remap[static_cast<std::size_t>(r)] = ic_rows + target_pr;
                packed_non_ic[static_cast<std::size_t>(target_pr)].push_back({lo, hi, uncut});
            } else {
                row_remap[static_cast<std::size_t>(r)] = ic_rows + static_cast<int>(packed_non_ic.size());
                packed_non_ic.push_back({{lo, hi, uncut}});
            }
        }

        for (std::size_t pr = 0; pr < packed_non_ic.size(); ++pr) {
            auto& segs = packed_non_ic[pr];
            if (segs.size() < 2) continue;
            std::sort(segs.begin(), segs.end(), [](const NonIcSeg& a, const NonIcSeg& b) {
                return a.min_c < b.min_c;
            });
            for (std::size_t s = 0; s + 1 < segs.size(); ++s) {
                const int cut_c = (segs[s].max_c + segs[s + 1].min_c) / 2;
                cuts.push_back({cut_c, ic_rows + static_cast<int>(pr)});
            }
        }
        total_rows = std::max(ic_rows + static_cast<int>(packed_non_ic.size()), min_rows);
    }

    auto map_r = [&](int r) -> int {
        if (r < 0 || r >= static_cast<int>(row_remap.size()) || row_remap[static_cast<std::size_t>(r)] < 0) return r;
        return row_remap[static_cast<std::size_t>(r)];
    };

    // 7. Tighten bounding box (shift left to remove unused left margin, trim unused right margin!)
    int min_c = core_min_c, max_c = core_max_c;
    for (const auto& t : terms) {
        min_c = std::min(min_c, t.pos.col);
        max_c = std::max(max_c, t.pos.col);
    }

    const int shift_c = std::max(0, min_c - 1);
    const int final_cols = std::max({8, max_c - shift_c + 2, min_columns});
    Board board = Board::create_stripboard(final_cols, std::max(4, total_rows));
    for (const auto& cut : cuts) {
        const int nr = (cut.row < ic_rows) ? cut.row : cut.row;
        board.add_track_cut({cut.col - shift_c, nr});
    }
    for (const auto& j : jumpers) board.add_jumper({j.a.col - shift_c, map_r(j.a.row)}, {j.b.col - shift_c, map_r(j.b.row)});
    for (auto t : terms) { t.pos.col -= shift_c; t.pos.row = map_r(t.pos.row); board.add_terminal(std::move(t)); }
    for (auto ic : placed_ics) {
        for (auto& p : ic.pins) { p.pos.col -= shift_c; p.pos.row = map_r(p.pos.row); }
        board.add_component(std::move(ic));
    }
    for (auto co : placed_others) {
        for (auto& p : co.pins) { p.pos.col -= shift_c; p.pos.row = map_r(p.pos.row); }
        board.add_component(std::move(co));
    }

    ValidationResult val = validate_layout(board, netlist);
    if (!val.valid) return false;

    out_candidate = LayoutCandidate{
        .variant_label = label,
        .board = std::move(board),
        .validation = std::move(val),
        .metrics = {},
    };
    out_candidate.metrics = evaluate_board_metrics(out_candidate.board);
    return true;
}

// Builds a validated enclosure-ready Stripboard layout using SA row optimization +
// TRUE 2D VERTICAL COLUMN-STACKING (components with non-overlapping row spans share columns,
// yielding compact square-ish boards that fit real 1590B / 1590BB pedal enclosures!).
bool build_stripboard_variant(
    const LayoutNetlist& netlist,
    int sa_iterations,
    std::uint32_t seed,
    bool enable_track_cut_packing,
    int min_packed_rows,
    int col_spacing,
    int min_columns,
    int min_rows,
    const std::string& label,
    LayoutCandidate& out_candidate) {
    const auto nets = collect_all_nets(netlist);
    if (nets.empty() || netlist.components.empty()) {
        return false;
    }

    std::mt19937 rng(seed);

    // 1. Simulated Annealing over net-to-row permutation to minimize vertical lead span.
    std::vector<int> perm(nets.size());
    std::iota(perm.begin(), perm.end(), 0);
    std::shuffle(perm.begin(), perm.end(), rng);

    std::unordered_map<std::string, int> net_to_row;
    auto sync_map = [&]() {
        for (std::size_t i = 0; i < nets.size(); ++i) {
            net_to_row[nets[i]] = perm[i];
        }
    };
    sync_map();

    double cur_cost = stripboard_row_cost(netlist, net_to_row);
    std::vector<int> best_perm = perm;
    double best_cost = cur_cost;

    if (nets.size() >= 2) {
        std::uniform_int_distribution<std::size_t> idx_dist(0, nets.size() - 1);
        std::uniform_real_distribution<double> u01(0.0, 1.0);

        for (int iter = 0; iter < sa_iterations; ++iter) {
            const double t = 8.0 * std::pow(0.01, static_cast<double>(iter) / std::max(1, sa_iterations));
            const std::size_t a = idx_dist(rng);
            const std::size_t b = idx_dist(rng);
            if (a == b) continue;

            std::swap(perm[a], perm[b]);
            sync_map();
            const double next_cost = stripboard_row_cost(netlist, net_to_row);
            const double delta = next_cost - cur_cost;
            if (delta <= 0.0 || u01(rng) < std::exp(-delta / std::max(1.0e-6, t))) {
                cur_cost = next_cost;
                if (cur_cost < best_cost) {
                    best_cost = cur_cost;
                    best_perm = perm;
                }
            } else {
                std::swap(perm[a], perm[b]);
                sync_map();
            }
        }
    }

    perm = best_perm;
    sync_map();

    // 2. Order components from input side to output side (BFS/topological sweep starting from "in").
    std::vector<std::size_t> comp_order;
    comp_order.reserve(netlist.components.size());
    std::vector<bool> comp_added(netlist.components.size(), false);
    std::unordered_set<std::string> visited_nets;
    visited_nets.insert("in");

    while (comp_order.size() < netlist.components.size()) {
        std::size_t best_idx = netlist.components.size();
        int best_score = -1;
        for (std::size_t i = 0; i < netlist.components.size(); ++i) {
            if (comp_added[i]) continue;
            int matches = 0;
            for (const auto& p : netlist.components[i].pins) {
                if (visited_nets.contains(p.net_name)) {
                    matches += is_ground_net(p.net_name) ? 1 : 4;
                }
            }
            if (matches > best_score) {
                best_score = matches;
                best_idx = i;
            }
        }
        if (best_idx >= netlist.components.size()) break;
        comp_added[best_idx] = true;
        comp_order.push_back(best_idx);
        for (const auto& p : netlist.components[best_idx].pins) {
            visited_nets.insert(p.net_name);
        }
    }

    // 3. TRUE 2D VERTICAL COLUMN-STACKING:
    //    Components with disjoint vertical [min_r, max_r] intervals share the same column!
    //    This shrinks stripboard width by ~2.5x so even complex pedals (JCM800, Big Muff)
    //    fit cleanly inside standard 1590B / 1590BB pedal enclosures!
    struct PendingComp {
        std::size_t spec_idx = 0;
        std::vector<GridPos> pin_positions;
    };

    std::unordered_map<std::string, int> net_min_col;
    std::unordered_map<std::string, int> net_max_col;
    auto record_net_col = [&](const std::string& net, int col) {
        if (!net_min_col.contains(net)) {
            net_min_col[net] = col;
            net_max_col[net] = col;
        } else {
            net_min_col[net] = std::min(net_min_col[net], col);
            net_max_col[net] = std::max(net_max_col[net], col);
        }
    };

    // Per-column list of occupied vertical row intervals [r_lo, r_hi]
    std::unordered_map<int, std::vector<std::pair<int, int>>> col_intervals;
    auto interval_fits = [&](int col, int r_lo, int r_hi) -> bool {
        auto it = col_intervals.find(col);
        if (it == col_intervals.end()) return true;
        for (const auto& [a, b] : it->second) {
            if (!(r_hi < a || r_lo > b)) {
                return false;
            }
        }
        return true;
    };
    auto occupy_interval = [&](int col, int r_lo, int r_hi) {
        col_intervals[col].push_back({r_lo, r_hi});
    };

    // Reserve column 1 for left-side external terminals ("in", "0", "vcc"); right side for "out".
    std::vector<std::pair<std::string, GridPos>> pending_terms;
    for (const auto& ext : netlist.external_nets) {
        if (ext != "out") {
            const int r = net_to_row.at(ext);
            pending_terms.push_back({ext, {1, r}});
            occupy_interval(1, r, r);
            record_net_col(ext, 1);
        }
    }

    int max_used_board_col = 2;
    const int step_c = std::max(1, col_spacing);
    std::vector<PendingComp> pending_comps;
    pending_comps.reserve(comp_order.size());

    for (std::size_t idx : comp_order) {
        const auto& spec = netlist.components[idx];
        // Determine relative column offset per pin (normally 0; +1 if two pins share the same row)
        std::vector<int> pin_rows;
        std::vector<int> pin_dc;
        pin_rows.reserve(spec.pins.size());
        pin_dc.reserve(spec.pins.size());
        std::unordered_map<int, int> row_dup_count;
        int comp_width = 1;
        int r_lo = std::numeric_limits<int>::max();
        int r_hi = std::numeric_limits<int>::min();
        for (const auto& p : spec.pins) {
            const int r = net_to_row.at(p.net_name);
            const int dc = row_dup_count[r]++;
            pin_rows.push_back(r);
            pin_dc.push_back(dc);
            comp_width = std::max(comp_width, dc + 1);
            r_lo = std::min(r_lo, r);
            r_hi = std::max(r_hi, r);
        }

        // Search leftmost valid column starting from col 3 (stepped by col_spacing)
        int chosen_col = 3;
        for (int c = 3; c < 400; c += step_c) {
            bool ok = true;
            for (int w = 0; w < comp_width; ++w) {
                if (!interval_fits(c + w, r_lo, r_hi)) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                chosen_col = c;
                break;
            }
        }

        PendingComp pc{.spec_idx = idx, .pin_positions = {}};
        for (std::size_t pi = 0; pi < spec.pins.size(); ++pi) {
            const int col = chosen_col + pin_dc[pi];
            const int r = pin_rows[pi];
            pc.pin_positions.push_back({col, r});
            record_net_col(spec.pins[pi].net_name, col);
            max_used_board_col = std::max(max_used_board_col, col);
        }
        for (int w = 0; w < comp_width; ++w) {
            occupy_interval(chosen_col + w, r_lo, r_hi);
        }
        pending_comps.push_back(std::move(pc));
    }

    // Place "out" terminal cleanly right next to the rightmost component (zero wasted empty columns!)
    int cur_col = max_used_board_col + 1;
    for (const auto& ext : netlist.external_nets) {
        if (ext == "out") {
            const int r = net_to_row.at(ext);
            pending_terms.push_back({ext, {cur_col, r}});
            record_net_col(ext, cur_col);
            cur_col += 1;
        }
    }

    // 4. Optional Enclosure-Aware Track-Cut Row Packing:
    //    Merges non-overlapping left/right nets onto shared rows ONLY when total rows exceed
    //    `min_packed_rows` (so we never squash a pedal into an awkward 5-row skinny ruler!).
    std::vector<int> row_remap(nets.size());
    std::iota(row_remap.begin(), row_remap.end(), 0);
    std::vector<GridPos> cuts;

    if (enable_track_cut_packing && static_cast<int>(nets.size()) > std::max(3, min_packed_rows)) {
        std::vector<std::string> row_to_net(nets.size());
        for (const auto& n : nets) {
            row_to_net[static_cast<std::size_t>(net_to_row.at(n))] = n;
        }

        struct PackedSegment {
            std::string net;
            int min_c = 0;
            int max_c = 0;
        };
        std::vector<std::vector<PackedSegment>> packed_rows;

        for (std::size_t r = 0; r < row_to_net.size(); ++r) {
            const std::string& net = row_to_net[r];
            const int n_min = net_min_col.contains(net) ? net_min_col[net] : 0;
            const int n_max = net_max_col.contains(net) ? net_max_col[net] : 0;

            int target_packed_row = -1;
            // Only start packing once we've filled at least `min_packed_rows` rows (gives square 1590B aspect!)
            if (static_cast<int>(packed_rows.size()) >= min_packed_rows &&
                !is_ground_net(net) && !is_vcc_net(net)) {
                for (std::size_t pr = 0; pr < packed_rows.size(); ++pr) {
                    bool fits = true;
                    for (const auto& seg : packed_rows[pr]) {
                        if (is_ground_net(seg.net) || is_vcc_net(seg.net)) {
                            fits = false;
                            break;
                        }
                        if (!(n_max + 2 <= seg.min_c || seg.max_c + 2 <= n_min)) {
                            fits = false;
                            break;
                        }
                    }
                    if (fits) {
                        target_packed_row = static_cast<int>(pr);
                        break;
                    }
                }
            }

            if (target_packed_row >= 0) {
                row_remap[r] = target_packed_row;
                packed_rows[static_cast<std::size_t>(target_packed_row)].push_back({net, n_min, n_max});
            } else {
                row_remap[r] = static_cast<int>(packed_rows.size());
                packed_rows.push_back({{net, n_min, n_max}});
            }
        }

        // Insert exact track cuts between sorted segments on each packed row
        for (std::size_t pr = 0; pr < packed_rows.size(); ++pr) {
            auto& segs = packed_rows[pr];
            if (segs.size() < 2) continue;
            std::sort(segs.begin(), segs.end(), [](const PackedSegment& a, const PackedSegment& b) {
                return a.min_c < b.min_c;
            });
            for (std::size_t s = 0; s + 1 < segs.size(); ++s) {
                const int cut_col = (segs[s].max_c + segs[s + 1].min_c) / 2;
                cuts.push_back({cut_col, static_cast<int>(pr)});
            }
        }
    }

    int final_rows = 0;
    for (int rr : row_remap) {
        final_rows = std::max(final_rows, rr + 1);
    }
    final_rows = std::max({2, final_rows, min_rows});
    const int final_cols = std::max({8, cur_col + 1, min_columns});

    Board board = Board::create_stripboard(final_cols, final_rows);
    for (const auto& cut : cuts) {
        board.add_track_cut(cut);
    }
    for (const auto& [net, pos] : pending_terms) {
        board.add_terminal({net, {pos.col, row_remap[static_cast<std::size_t>(pos.row)]}});
    }
    for (const auto& pc : pending_comps) {
        const auto& spec = netlist.components[pc.spec_idx];
        PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
        for (std::size_t i = 0; i < spec.pins.size(); ++i) {
            const GridPos p = pc.pin_positions[i];
            placed.pins.push_back({
                spec.pins[i].pin_name,
                spec.pins[i].net_name,
                {p.col, row_remap[static_cast<std::size_t>(p.row)]},
            });
        }
        board.add_component(std::move(placed));
    }

    ValidationResult val = validate_layout(board, netlist);
    if (!val.valid) {
        return false;
    }

    out_candidate = LayoutCandidate{
        .variant_label = label,
        .board = std::move(board),
        .validation = std::move(val),
        .metrics = evaluate_board_metrics(out_candidate.board), // recalculated below
    };
    out_candidate.metrics = evaluate_board_metrics(out_candidate.board);
    return true;
}

// Returns canonical physical DIP-8 pin offset (dc in 0..3, row in {6,7}) for a DIP-8 IC
// straddling the breadboard center trench:
//   Bottom row 7 (below trench): Pin 1 (dc=0), Pin 2 (dc=1), Pin 3 (dc=2), Pin 4 (dc=3)
//   Top    row 6 (above trench): Pin 8 (dc=0), Pin 7 (dc=1), Pin 6 (dc=2), Pin 5 (dc=3)
GridPos dip8_pin_offset(
    const std::string& comp_id,
    const std::string& value_label,
    const std::string& pin_name,
    std::size_t pin_idx) {
    // Explicit DIP-8 numbered pins ("1".."8")
    if (pin_name == "1") return {0, 7};
    if (pin_name == "2") return {1, 7};
    if (pin_name == "3") return {2, 7};
    if (pin_name == "4") return {3, 7};
    if (pin_name == "5") return {3, 6};
    if (pin_name == "6") return {2, 6};
    if (pin_name == "7") return {1, 6};
    if (pin_name == "8") return {0, 6};

    std::string model = value_label;
    for (char& ch : model) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    const bool is_lm386 = (model.find("386") != std::string::npos);
    const bool is_single = (model.find("741") != std::string::npos ||
                            model.find("308") != std::string::npos ||
                            model.find("071") != std::string::npos);
    const bool is_ch_b = (!comp_id.empty() && (comp_id.back() == 'B' || comp_id.back() == 'b'));

    if (is_lm386) {
        if (pin_name == "in_neg") return {1, 7}; // Pin 2
        if (pin_name == "in_pos") return {2, 7}; // Pin 3
        if (pin_name == "out")    return {3, 6}; // Pin 5
    } else if (is_single) {
        if (pin_name == "in_neg") return {1, 7}; // Pin 2
        if (pin_name == "in_pos") return {2, 7}; // Pin 3
        if (pin_name == "out")    return {2, 6}; // Pin 6
    } else if (is_ch_b) {
        // Dual OpAmp Channel B (TL072 / JRC4558 / NE5532): Pins 5 (+), 6 (-), 7 (out)
        if (pin_name == "in_pos") return {3, 6}; // Pin 5
        if (pin_name == "in_neg") return {2, 6}; // Pin 6
        if (pin_name == "out")    return {1, 6}; // Pin 7
    } else {
        // Dual OpAmp Channel A (TL072 / JRC4558 / NE5532): Pins 1 (out), 2 (-), 3 (+)
        if (pin_name == "out")    return {0, 7}; // Pin 1
        if (pin_name == "in_neg") return {1, 7}; // Pin 2
        if (pin_name == "in_pos") return {2, 7}; // Pin 3
    }

    // Fallback: sequential DIP-8 layout (1-4 bottom, 5-8 top)
    if (pin_idx < 4) return {static_cast<int>(pin_idx), 7};
    return {std::max(0, 7 - static_cast<int>(pin_idx)), 6};
}

bool is_rigid_ic(const LayoutComponentSpec& spec) {
    return spec.type == "OpAmp" || spec.type == "IC";
}

bool is_rigid_3pin(const LayoutComponentSpec& spec) {
    return spec.type == "Pot" || spec.type == "BJT" || spec.type == "Bjt" ||
           spec.type == "JFET" || spec.type == "Jfet" || spec.type == "Triode";
}

// Builds a realistic, validated Breadboard layout:
//  - DIP-8 ICs straddle the center trench (pins 1-4 on row 7, pins 8-5 on row 6).
//  - 3-pin Pots, BJTs, and JFETs occupy 3 consecutive columns (1-2-3 in a straight row).
//  - 2-pin passives (R, C, Diode) bridge directly across nearby 5-hole strips and power rails.
bool build_breadboard_variant(
    const LayoutNetlist& netlist,
    int /*sa_iterations*/,
    std::uint32_t /*seed*/,
    int col_stride,
    const std::string& label,
    LayoutCandidate& out_candidate) {
    const auto all_nets = collect_all_nets(netlist);
    if (all_nets.empty() || netlist.components.empty()) {
        return false;
    }

    auto canonical_net = [](const std::string& n) -> std::string {
        if (is_ground_net(n)) return "0";
        if (is_vcc_net(n)) return "vcc";
        return n;
    };

    // Order components left-to-right from "in" so the breadboard reads naturally.
    std::vector<std::size_t> comp_order;
    comp_order.reserve(netlist.components.size());
    std::vector<bool> added(netlist.components.size(), false);
    std::unordered_set<std::string> seen_nets{"in"};
    while (comp_order.size() < netlist.components.size()) {
        std::size_t best_i = netlist.components.size();
        int best_sc = -1;
        for (std::size_t i = 0; i < netlist.components.size(); ++i) {
            if (added[i]) continue;
            int sc = 0;
            for (const auto& p : netlist.components[i].pins) {
                if (seen_nets.contains(p.net_name)) {
                    sc += is_ground_net(p.net_name) ? 1 : 4;
                }
            }
            if (sc > best_sc) {
                best_sc = sc;
                best_i = i;
            }
        }
        if (best_i >= netlist.components.size()) break;
        added[best_i] = true;
        comp_order.push_back(best_i);
        for (const auto& p : netlist.components[best_i].pins) {
            seen_nets.insert(p.net_name);
        }
    }

    // Estimate generous breadboard width (real breadboards have 30-63 columns).
    int est_cols = 14;
    for (const auto& c : netlist.components) {
        if (is_rigid_ic(c)) est_cols += 4 + std::max(2, col_stride);
        else if (is_rigid_3pin(c)) est_cols += 3 + std::max(2, col_stride);
        else est_cols += 1 + std::max(1, col_stride);
    }
    const int total_cols = std::max(30, est_cols + 32);
    Board board = Board::create_breadboard(total_cols);

    // Track per-strip ownership: strip_owner[half][col], half=0 (top rows 2..6), half=1 (bottom rows 7..11)
    std::vector<std::string> strip_owner[2];
    strip_owner[0].assign(static_cast<std::size_t>(total_cols), "");
    strip_owner[1].assign(static_cast<std::size_t>(total_cols), "");

    // Track occupied holes [row][col]
    std::vector<std::vector<bool>> hole_used(
        Board::kBreadboardRows, std::vector<bool>(static_cast<std::size_t>(total_cols), false));

    // Bridge top and bottom GND/VCC rails at column 0 so bottom components reach GND/VCC directly!
    bool has_vcc = false;
    for (const auto& n : all_nets) {
        if (is_vcc_net(n)) has_vcc = true;
    }
    board.add_jumper({0, 1}, {0, 13});
    hole_used[1][0] = true;
    hole_used[13][0] = true;
    if (has_vcc) {
        board.add_jumper({0, 0}, {0, 12});
        hole_used[0][0] = true;
        hole_used[12][0] = true;
    }

    // Track primary strip (col, half) per signal net so secondary strips can jumper back cleanly.
    struct StripRef {
        int col = -1;
        int half = 0; // 0 = top (2..6), 1 = bottom (7..11)
    };
    std::unordered_map<std::string, std::vector<StripRef>> net_strips;

    auto find_free_hole_in_strip = [&](int col, int half, bool prefer_inner, GridPos& out_p) -> bool {
        if (col < 1 || col >= total_cols - 1) return false;
        const int r0 = (half == 0) ? 2 : 7;
        const int r1 = (half == 0) ? 6 : 11;
        if (prefer_inner) {
            for (int r = (half == 0 ? r1 : r0); (half == 0 ? r >= r0 : r <= r1); r += (half == 0 ? -1 : 1)) {
                if (!hole_used[static_cast<std::size_t>(r)][static_cast<std::size_t>(col)]) {
                    out_p = {col, r};
                    return true;
                }
            }
        } else {
            for (int r = (half == 0 ? r0 : r1); (half == 0 ? r <= r1 : r >= r0); r += (half == 0 ? 1 : -1)) {
                if (!hole_used[static_cast<std::size_t>(r)][static_cast<std::size_t>(col)]) {
                    out_p = {col, r};
                    return true;
                }
            }
        }
        return false;
    };

    auto claim_hole = [&](GridPos p) {
        hole_used[static_cast<std::size_t>(p.row)][static_cast<std::size_t>(p.col)] = true;
    };

    auto find_free_rail_hole = [&](const std::string& rail_net, int preferred_col, int preferred_half, GridPos& out_p) -> bool {
        const int primary_r = (rail_net == "0") ? (preferred_half == 0 ? 1 : 13) : (preferred_half == 0 ? 0 : 12);
        const int fallback_r = (rail_net == "0") ? (preferred_half == 0 ? 13 : 1) : (preferred_half == 0 ? 12 : 0);
        for (int r : {primary_r, fallback_r}) {
            int best_c = -1;
            int best_d = std::numeric_limits<int>::max();
            for (int c = 1; c < total_cols - 1; ++c) {
                if (!hole_used[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)]) {
                    const int d = std::abs(c - std::max(1, preferred_col));
                    if (d < best_d) {
                        best_d = d;
                        best_c = c;
                    }
                }
            }
            if (best_c >= 0) {
                out_p = {best_c, r};
                return true;
            }
        }
        return false;
    };

    // Connects a newly claimed strip (col, half) to an existing strip of `cnet` (or power rail).
    auto attach_strip_to_net = [&](int col, int half, const std::string& cnet) -> bool {
        strip_owner[half][static_cast<std::size_t>(col)] = cnet;
        if (cnet == "0" || cnet == "vcc") {
            GridPos strip_h{}, rail_h{};
            if (!find_free_hole_in_strip(col, half, false, strip_h)) return false;
            if (!find_free_rail_hole(cnet, col, half, rail_h)) return false;
            claim_hole(strip_h);
            claim_hole(rail_h);
            board.add_jumper(strip_h, rail_h);
            return true;
        }
        auto& list = net_strips[cnet];
        if (!list.empty()) {
            // Find closest existing strip for `cnet` that still has a free hole
            int best_idx = -1;
            int best_d = std::numeric_limits<int>::max();
            GridPos target_h{};
            for (std::size_t i = 0; i < list.size(); ++i) {
                GridPos cand_h{};
                if (find_free_hole_in_strip(list[i].col, list[i].half, true, cand_h)) {
                    const int d = std::abs(list[i].col - col) + (list[i].half == half ? 0 : 2);
                    if (d < best_d) {
                        best_d = d;
                        best_idx = static_cast<int>(i);
                        target_h = cand_h;
                    }
                }
            }
            GridPos src_h{};
            if (best_idx < 0 || !find_free_hole_in_strip(col, half, true, src_h)) {
                return false;
            }
            claim_hole(src_h);
            claim_hole(target_h);
            board.add_jumper(src_h, target_h);
        }
        list.push_back({col, half});
        return true;
    };

    // Allocates a free strip near `preferred_col` for a signal net.
    auto alloc_strip_for_net = [&](const std::string& cnet, int preferred_col, int preferred_half) -> bool {
        int best_c = -1;
        int best_h = preferred_half;
        int best_d = std::numeric_limits<int>::max();
        for (int h : {preferred_half, 1 - preferred_half}) {
            for (int c = 2; c < total_cols - 2; ++c) {
                if (strip_owner[h][static_cast<std::size_t>(c)].empty()) {
                    const int d = std::abs(c - std::max(2, preferred_col)) + (h == preferred_half ? 0 : 6);
                    if (d < best_d) {
                        best_d = d;
                        best_c = c;
                        best_h = h;
                    }
                }
            }
            if (best_c >= 0 && best_h == preferred_half) break;
        }
        if (best_c < 0) return false;
        return attach_strip_to_net(best_c, best_h, cnet);
    };

    auto count_free_holes_in_strip = [&](int col, int half) -> int {
        if (col < 1 || col >= total_cols - 1) return 0;
        const int r0 = (half == 0) ? 2 : 7;
        const int r1 = (half == 0) ? 6 : 11;
        int cnt = 0;
        for (int r = r0; r <= r1; ++r) {
            if (!hole_used[static_cast<std::size_t>(r)][static_cast<std::size_t>(col)]) {
                ++cnt;
            }
        }
        return cnt;
    };

    // Takes a free hole on `cnet` closest horizontally to `preferred_col` (always reserving 1 hole
    // per strip so a new strip can always be bridged cleanly if demand grows!).
    auto take_hole_for_net = [&](const std::string& raw_net, int preferred_col, int preferred_half, GridPos& out_p) -> bool {
        const std::string cnet = canonical_net(raw_net);
        if (cnet == "0" || cnet == "vcc") {
            if (!find_free_rail_hole(cnet, preferred_col, preferred_half, out_p)) return false;
            claim_hole(out_p);
            return true;
        }
        auto try_existing = [&](int min_free_required) -> bool {
            auto it = net_strips.find(cnet);
            if (it == net_strips.end()) return false;
            int best_d = std::numeric_limits<int>::max();
            bool found = false;
            for (const auto& sr : it->second) {
                if (count_free_holes_in_strip(sr.col, sr.half) < min_free_required) continue;
                GridPos cand{};
                if (find_free_hole_in_strip(sr.col, sr.half, false, cand)) {
                    const int d = (preferred_col >= 0 ? std::abs(sr.col - preferred_col) : sr.col) +
                                  (sr.half == preferred_half ? 0 : 4);
                    if (d < best_d) {
                        best_d = d;
                        out_p = cand;
                        found = true;
                    }
                }
            }
            return found;
        };

        if (try_existing(2)) {
            claim_hole(out_p);
            return true;
        }
        if (alloc_strip_for_net(cnet, preferred_col >= 0 ? preferred_col : 3, preferred_half)) {
            if (try_existing(2)) {
                claim_hole(out_p);
                return true;
            }
        }
        if (try_existing(1)) {
            claim_hole(out_p);
            return true;
        }
        return false;
    };

    // 1. Place all rigid multi-pin parts FIRST with exact real breadboard footprints:
    //    - DIP-8 ICs: 4 consecutive columns straddling trench (row 7 = pins 1..4, row 6 = pins 8..5)
    //    - Pots: 3 consecutive columns on bottom row 9 (pins 1=ccw, 2=wiper, 3=cw)
    //    - BJTs & JFETs: 3 consecutive columns on top row 4 (pins 1, 2, 3)
    std::vector<bool> comp_placed(netlist.components.size(), false);
    int cur_rigid_col = 4;
    const int rigid_gap = std::max(2, col_stride + 1);

    for (std::size_t idx : comp_order) {
        const auto& spec = netlist.components[idx];
        if (!is_rigid_ic(spec) && !is_rigid_3pin(spec)) continue;

        if (is_rigid_ic(spec)) {
            // Find 4 consecutive columns where BOTH top and bottom strips are completely free
            int base_c = -1;
            for (int c = cur_rigid_col; c + 3 < total_cols - 2; ++c) {
                bool ok = true;
                for (int k = 0; k < 4; ++k) {
                    if (!strip_owner[0][static_cast<std::size_t>(c + k)].empty() ||
                        !strip_owner[1][static_cast<std::size_t>(c + k)].empty()) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    base_c = c;
                    break;
                }
            }
            if (base_c < 0) return false;

            PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
            for (std::size_t pi = 0; pi < spec.pins.size(); ++pi) {
                const GridPos off = dip8_pin_offset(spec.id, spec.value_label, spec.pins[pi].pin_name, pi);
                const GridPos pos{base_c + off.col, off.row};
                const int half = (pos.row <= 6) ? 0 : 1;
                const std::string cnet = canonical_net(spec.pins[pi].net_name);
                claim_hole(pos);
                if (strip_owner[half][static_cast<std::size_t>(pos.col)].empty()) {
                    if (!attach_strip_to_net(pos.col, half, cnet)) return false;
                }
                placed.pins.push_back({spec.pins[pi].pin_name, spec.pins[pi].net_name, pos});
            }
            // Reserve remaining unused DIP-8 body columns so nothing shorts across the chip
            for (int k = 0; k < 4; ++k) {
                if (strip_owner[0][static_cast<std::size_t>(base_c + k)].empty()) {
                    strip_owner[0][static_cast<std::size_t>(base_c + k)] = "__IC_NC__";
                }
                if (strip_owner[1][static_cast<std::size_t>(base_c + k)].empty()) {
                    strip_owner[1][static_cast<std::size_t>(base_c + k)] = "__IC_NC__";
                }
            }
            board.add_component(std::move(placed));
            comp_placed[idx] = true;
            cur_rigid_col = base_c + 4 + rigid_gap;
        } else if (is_rigid_3pin(spec)) {
            const bool is_pot = (spec.type == "Pot");
            const int half = is_pot ? 1 : 0; // Pots cleanly on bottom half (row 9), BJTs/JFETs on top half (row 4)
            const int pin_row = is_pot ? 9 : 4;

            int base_c = -1;
            for (int c = cur_rigid_col; c + 2 < total_cols - 2; ++c) {
                bool ok = true;
                for (int k = 0; k < 3; ++k) {
                    if (!strip_owner[half][static_cast<std::size_t>(c + k)].empty()) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    base_c = c;
                    break;
                }
            }
            if (base_c < 0) {
                // Retry scanning from column 3 in case earlier columns are free on this half
                for (int c = 3; c + 2 < total_cols - 2; ++c) {
                    bool ok = true;
                    for (int k = 0; k < 3; ++k) {
                        if (!strip_owner[half][static_cast<std::size_t>(c + k)].empty()) {
                            ok = false;
                            break;
                        }
                    }
                    if (ok) {
                        base_c = c;
                        break;
                    }
                }
            }
            if (base_c < 0) return false;

            // Canonical pin order 1-2-3:
            //   Pot:  1=ccw (col+0), 2=wiper (col+1), 3=cw (col+2)
            //   BJT:  1=e   (col+0), 2=b     (col+1), 3=c  (col+2)
            //   JFET: 1=d   (col+0), 2=s     (col+1), 3=g  (col+2)
            auto pin_col_slot = [&](const std::string& pname, std::size_t pi) -> int {
                if (is_pot) {
                    if (pname == "ccw" || pname == "1") return 0;
                    if (pname == "wiper" || pname == "2") return 1;
                    if (pname == "cw" || pname == "3") return 2;
                } else if (spec.type == "BJT" || spec.type == "Bjt") {
                    if (pname == "e") return 0;
                    if (pname == "b") return 1;
                    if (pname == "c") return 2;
                } else if (spec.type == "Triode") {
                    if (pname == "p") return 0;
                    if (pname == "g") return 1;
                    if (pname == "k") return 2;
                } else {
                    if (pname == "d") return 0;
                    if (pname == "s") return 1;
                    if (pname == "g") return 2;
                }
                return static_cast<int>(pi % 3);
            };

            PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
            for (std::size_t pi = 0; pi < spec.pins.size(); ++pi) {
                const int slot_k = pin_col_slot(spec.pins[pi].pin_name, pi);
                const GridPos pos{base_c + slot_k, pin_row};
                const std::string cnet = canonical_net(spec.pins[pi].net_name);
                claim_hole(pos);
                if (!attach_strip_to_net(pos.col, half, cnet)) return false;
                placed.pins.push_back({spec.pins[pi].pin_name, spec.pins[pi].net_name, pos});
            }
            board.add_component(std::move(placed));
            comp_placed[idx] = true;
            cur_rigid_col = std::max(cur_rigid_col, base_c + 3 + rigid_gap);
        }
    }

    // 2. Place remaining 2-pin components (R, C, Diode) in topological left-to-right order
    int passive_hint_col = 3;
    for (std::size_t idx : comp_order) {
        if (comp_placed[idx]) continue;
        const auto& spec = netlist.components[idx];
        PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
        placed.pins.resize(spec.pins.size());

        // Place signal pins first so power-rail pins land right above/below the signal pin!
        int anchor_col = passive_hint_col;
        int anchor_half = 0;
        for (std::size_t i = 0; i < spec.pins.size(); ++i) {
            const std::string cnet = canonical_net(spec.pins[i].net_name);
            if (cnet != "0" && cnet != "vcc") {
                GridPos p{};
                if (!take_hole_for_net(spec.pins[i].net_name, anchor_col, anchor_half, p)) return false;
                placed.pins[i] = {spec.pins[i].pin_name, spec.pins[i].net_name, p};
                anchor_col = p.col;
                anchor_half = (p.row <= 6) ? 0 : 1;
            }
        }
        for (std::size_t i = 0; i < spec.pins.size(); ++i) {
            const std::string cnet = canonical_net(spec.pins[i].net_name);
            if (cnet == "0" || cnet == "vcc") {
                GridPos p{};
                if (!take_hole_for_net(spec.pins[i].net_name, anchor_col, anchor_half, p)) return false;
                placed.pins[i] = {spec.pins[i].pin_name, spec.pins[i].net_name, p};
            }
        }
        board.add_component(std::move(placed));
        comp_placed[idx] = true;
        passive_hint_col = std::min(total_cols - 4, anchor_col + std::max(1, col_stride));
    }

    // 3. Place external terminals ("in" on left, "out" on right, "0"/"vcc" on top rails)
    for (const auto& ext : netlist.external_nets) {
        const std::string cnet = canonical_net(ext);
        int pref_col = 2;
        if (ext == "out") pref_col = total_cols - 3;
        else if (cnet == "0" || cnet == "vcc") pref_col = 1;
        GridPos p{};
        if (!take_hole_for_net(ext, pref_col, 0, p)) return false;
        board.add_terminal({ext, p});
    }

    // Trim unused trailing columns for a clean, tight breadboard frame!
    int max_used_col = 20;
    for (const auto& c : board.components()) {
        for (const auto& p : c.pins) max_used_col = std::max(max_used_col, p.pos.col);
    }
    for (const auto& j : board.jumpers()) {
        max_used_col = std::max({max_used_col, j.a.col, j.b.col});
    }
    for (const auto& t : board.terminals()) {
        max_used_col = std::max(max_used_col, t.pos.col);
    }
    const int trimmed_cols = std::min(total_cols, max_used_col + 3);
    if (trimmed_cols < total_cols) {
        Board trimmed = Board::create_breadboard(trimmed_cols);
        for (const auto& j : board.jumpers()) trimmed.add_jumper(j.a, j.b);
        for (const auto& t : board.terminals()) trimmed.add_terminal(t);
        for (const auto& c : board.components()) trimmed.add_component(c);
        board = std::move(trimmed);
    }

    ValidationResult val = validate_layout(board, netlist);
    if (!val.valid) {
        return false;
    }

    out_candidate = LayoutCandidate{
        .variant_label = label,
        .board = std::move(board),
        .validation = std::move(val),
        .metrics = {},
    };
    out_candidate.metrics = evaluate_board_metrics(out_candidate.board);
    return true;
}

} // namespace

std::vector<LayoutCandidate> auto_route_netlist(
    const LayoutNetlist& netlist,
    const AutoRouteOptions& options) {
    std::vector<LayoutCandidate> candidates;
    const int target_count = std::clamp(options.max_candidates, 1, 5);

    if (options.board_type == BoardType::Stripboard) {
        struct StripConfig {
            const char* name;
            bool pack_cuts;
            int min_packed_rows;
            int col_spacing;
            int min_cols;
            int min_rows;
            std::uint32_t seed_offset;
        };

        std::vector<StripConfig> configs;
        switch (options.stripboard_style) {
        case StripboardStyle::Pedal1590B:
            configs.push_back({"1590B Pedal (Real DIP-8 + Compact)", true, 9, 1, options.min_columns, options.min_rows, 0});
            break;
        case StripboardStyle::Pedal1590BB:
            configs.push_back({"1590BB Pedal (0 Cuts, Stacked)", false, 0, 1, options.min_columns, options.min_rows, 101});
            break;
        case StripboardStyle::CompactCuts:
            configs.push_back({"Mini (Max Cuts + Stacked)", true, 6, 1, options.min_columns, options.min_rows, 202});
            break;
        case StripboardStyle::SpacedEasy:
            configs.push_back({"Easy-Solder (Spaced x2)", false, 0, 2, options.min_columns, options.min_rows, 303});
            break;
        case StripboardStyle::Auto:
        default:
            configs.push_back({"1590B Pedal (Real DIP-8 + Compact)", true, 9, 1, options.min_columns, options.min_rows, 0});
            configs.push_back({"1590BB Pedal (0 Cuts, Stacked)", false, 0, 1, options.min_columns, options.min_rows, 101});
            configs.push_back({"Easy-Solder (Spaced x2)", false, 0, 2, options.min_columns, options.min_rows, 202});
            break;
        }

        for (const auto& cfg : configs) {
            LayoutCandidate cand;
            // When track cuts are allowed and circuit has DIP-8 ICs, prefer true 4x4 DIP-8 Vero placement!
            if (cfg.pack_cuts &&
                build_stripboard_real_dip8(
                    netlist,
                    cfg.col_spacing,
                    cfg.min_cols,
                    cfg.min_rows,
                    cfg.name,
                    cand)) {
                candidates.push_back(std::move(cand));
                continue;
            }
            if (build_stripboard_variant(
                    netlist,
                    options.sa_iterations,
                    options.seed + cfg.seed_offset,
                    cfg.pack_cuts,
                    cfg.min_packed_rows,
                    cfg.col_spacing,
                    cfg.min_cols,
                    cfg.min_rows,
                    cfg.name,
                    cand)) {
                candidates.push_back(std::move(cand));
            }
        }
    } else {
        struct BbConfig {
            const char* name;
            int col_stride;
            std::uint32_t seed_offset;
        };
        const BbConfig configs[] = {
            {"Standard Breadboard (Real IC/Pot Pins)", 1, 0},
            {"Spacious Breadboard (Easy Probe)", 2, 101},
        };
        for (const auto& cfg : configs) {
            LayoutCandidate cand;
            if (build_breadboard_variant(
                    netlist,
                    options.sa_iterations,
                    options.seed + cfg.seed_offset,
                    cfg.col_stride,
                    cfg.name,
                    cand)) {
                candidates.push_back(std::move(cand));
            }
        }
    }

    if (options.stripboard_style == StripboardStyle::Auto) {
        std::sort(candidates.begin(), candidates.end(), [](const LayoutCandidate& a, const LayoutCandidate& b) {
            return a.metrics.penalty_score < b.metrics.penalty_score;
        });
    }

    if (static_cast<int>(candidates.size()) > target_count) {
        candidates.resize(static_cast<std::size_t>(target_count));
    }
    return candidates;
}

} // namespace tonegrid::layout
