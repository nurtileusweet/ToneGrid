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

// Builds a validated Stripboard layout from an SA-optimized row order.
// If enable_track_cut_packing is true, merges non-overlapping left/right nets onto shared rows
// separated by an explicit track cut to shrink vertical height.
bool build_stripboard_variant(
    const LayoutNetlist& netlist,
    int sa_iterations,
    std::uint32_t seed,
    bool enable_track_cut_packing,
    int col_spacing,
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

    // 3. Assign initial columns per component (handling multiple pins on the same row cleanly).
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

    // Reserve column 1 for left-side external terminals ("in", "0", "vcc"); right side for "out".
    std::vector<std::pair<std::string, GridPos>> pending_terms;
    for (const auto& ext : netlist.external_nets) {
        if (ext != "out") {
            const int r = net_to_row.at(ext);
            pending_terms.push_back({ext, {1, r}});
            record_net_col(ext, 1);
        }
    }

    int cur_col = 3;
    std::vector<PendingComp> pending_comps;
    pending_comps.reserve(comp_order.size());

    for (std::size_t idx : comp_order) {
        const auto& spec = netlist.components[idx];
        PendingComp pc{.spec_idx = idx, .pin_positions = {}};
        std::unordered_map<int, int> row_next_col;
        int max_used_col = cur_col;

        for (const auto& p : spec.pins) {
            const int r = net_to_row.at(p.net_name);
            int c = cur_col;
            if (auto it = row_next_col.find(r); it != row_next_col.end()) {
                c = it->second;
            }
            row_next_col[r] = c + 1;
            max_used_col = std::max(max_used_col, c);
            pc.pin_positions.push_back({c, r});
            record_net_col(p.net_name, c);
        }
        pending_comps.push_back(std::move(pc));
        cur_col = max_used_col + std::max(1, col_spacing);
    }

    // Place "out" terminal on the right edge of the circuit
    for (const auto& ext : netlist.external_nets) {
        if (ext == "out") {
            const int r = net_to_row.at(ext);
            const int out_col = cur_col;
            pending_terms.push_back({ext, {out_col, r}});
            record_net_col(ext, out_col);
            cur_col = out_col + 1;
        }
    }

    // 4. Optional Track-Cut Row Packing: merge pairs of nets whose [min_col, max_col] intervals
    //    have >= 2 columns of separation so a single track cut cleanly isolates them on one strip!
    std::vector<int> row_remap(nets.size());
    std::iota(row_remap.begin(), row_remap.end(), 0);
    std::vector<GridPos> cuts;

    if (enable_track_cut_packing && nets.size() >= 3) {
        // Order rows by assigned row index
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
            // Don't pack ground or vcc rails (keeping power rails uncut is best practice)
            if (!is_ground_net(net) && !is_vcc_net(net)) {
                for (std::size_t pr = 0; pr < packed_rows.size(); ++pr) {
                    bool fits = true;
                    for (const auto& seg : packed_rows[pr]) {
                        if (is_ground_net(seg.net) || is_vcc_net(seg.net)) {
                            fits = false;
                            break;
                        }
                        // Need at least 1 empty hole between intervals for the track cut!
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
    const int final_cols = std::max(8, cur_col + 1);

    Board board = Board::create_stripboard(final_cols, std::max(2, final_rows));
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

// Builds a validated Breadboard layout (power rails for GND/VCC + SA-optimized 5-pin columns).
bool build_breadboard_variant(
    const LayoutNetlist& netlist,
    int sa_iterations,
    std::uint32_t seed,
    int col_stride,
    const std::string& label,
    LayoutCandidate& out_candidate) {
    const auto all_nets = collect_all_nets(netlist);
    if (all_nets.empty() || netlist.components.empty()) {
        return false;
    }

    // Count how many physical holes each net needs (pins + external terminals).
    std::unordered_map<std::string, int> net_pin_demand;
    for (const auto& ext : netlist.external_nets) {
        net_pin_demand[ext] += 1;
    }
    for (const auto& c : netlist.components) {
        for (const auto& p : c.pins) {
            net_pin_demand[p.net_name] += 1;
        }
    }

    std::vector<std::string> signal_nets;
    for (const auto& n : all_nets) {
        if (!is_ground_net(n) && !is_vcc_net(n)) {
            signal_nets.push_back(n);
        }
    }

    // How many 5-pin strips does each signal net need? (Each extra strip needs 1 jumper hole on both ends!)
    struct NetSlotPlan {
        std::string net;
        int strips_needed = 1; // 1 strip = 5 holes; 2 strips bridged = 8 usable holes; 3 strips = 11 holes
    };
    std::vector<NetSlotPlan> plans;
    int total_signal_strips = 0;
    for (const auto& n : signal_nets) {
        const int demand = net_pin_demand[n];
        int strips = 1;
        while (strips * 5 - (strips - 1) * 2 < demand) {
            ++strips;
        }
        plans.push_back({n, strips});
        total_signal_strips += strips;
    }

    // Use SA to optimize the ordering of signal_nets across columns (alternating top/bottom strips
    // when col_stride == 1 for ultra-compact boards, or top-first when col_stride >= 2).
    std::mt19937 rng(seed);
    std::vector<std::size_t> order(plans.size());
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.end(), rng);

    auto net_col_map = [&](const std::vector<std::size_t>& ord) {
        std::unordered_map<std::string, int> m;
        int col = 3;
        for (std::size_t idx : ord) {
            m[plans[idx].net] = col;
            col += std::max(1, col_stride) + (plans[idx].strips_needed > 2 ? (plans[idx].strips_needed - 1) : 0);
        }
        return m;
    };

    auto eval_order = [&](const std::vector<std::size_t>& ord) {
        const auto cols = net_col_map(ord);
        double cost = 0.0;
        for (const auto& c : netlist.components) {
            int c_min = std::numeric_limits<int>::max();
            int c_max = std::numeric_limits<int>::min();
            for (const auto& p : c.pins) {
                auto it = cols.find(p.net_name);
                if (it != cols.end()) {
                    c_min = std::min(c_min, it->second);
                    c_max = std::max(c_max, it->second);
                }
            }
            if (c_min <= c_max) {
                const int span = c_max - c_min;
                cost += static_cast<double>(span) + 0.25 * static_cast<double>(span * span);
            }
        }
        return cost;
    };

    double cur_cost = eval_order(order);
    std::vector<std::size_t> best_order = order;
    double best_cost = cur_cost;

    if (plans.size() >= 2) {
        std::uniform_int_distribution<std::size_t> dist(0, plans.size() - 1);
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        for (int iter = 0; iter < sa_iterations; ++iter) {
            const double t = 8.0 * std::pow(0.01, static_cast<double>(iter) / std::max(1, sa_iterations));
            const std::size_t a = dist(rng);
            const std::size_t b = dist(rng);
            if (a == b) continue;
            std::swap(order[a], order[b]);
            const double next_cost = eval_order(order);
            const double delta = next_cost - cur_cost;
            if (delta <= 0.0 || u01(rng) < std::exp(-delta / std::max(1.0e-6, t))) {
                cur_cost = next_cost;
                if (cur_cost < best_cost) {
                    best_cost = cur_cost;
                    best_order = order;
                }
            } else {
                std::swap(order[a], order[b]);
            }
        }
    }

    // Allocate exact physical holes per net!
    const int min_cols = std::max(24, total_signal_strips * (col_stride + 1) + 8);
    Board board = Board::create_breadboard(min_cols);

    std::unordered_map<std::string, std::vector<GridPos>> net_free_holes;

    // Power rails: GND on row 1 (top -) & VCC on row 0 (top +)
    for (int c = 1; c < min_cols - 1; ++c) {
        net_free_holes["0"].push_back({c, 1});
        net_free_holes["vcc"].push_back({c, 0});
    }

    int next_col = 3;
    for (std::size_t idx : best_order) {
        const auto& plan = plans[idx];
        std::vector<GridPos> holes;

        if (plan.strips_needed == 1) {
            // Single 5-pin top strip (rows 2..6) at next_col
            for (int r = 2; r <= 6; ++r) {
                holes.push_back({next_col, r});
            }
            next_col += std::max(1, col_stride);
        } else {
            // Bridge top strip (rows 2..6) across center trench to bottom strip (rows 7..11) at next_col,
            // and if > 2 strips needed, chain to adjacent columns.
            int prev_bridge_col = next_col;
            bool prev_is_top = true;
            for (int s = 0; s < plan.strips_needed; ++s) {
                const bool is_top = (s % 2 == 0);
                const int col = next_col + (s / 2);
                if (s == 0) {
                    // Reserve row 6 for bridge jumper
                    for (int r = 2; r <= 5; ++r) holes.push_back({col, r});
                } else if (is_top) {
                    // Jumper from previous bottom strip (row 7) to this top strip (row 6)
                    board.add_jumper({prev_bridge_col, 8}, {col, 6});
                    const int r_end = (s + 1 < plan.strips_needed) ? 4 : 5;
                    for (int r = 2; r <= r_end; ++r) holes.push_back({col, r});
                } else {
                    // Jumper from previous top strip (row 6 or 5) to this bottom strip (row 7)
                    const int from_r = (s == 1) ? 6 : 5;
                    board.add_jumper({prev_bridge_col, from_r}, {col, 7});
                    const int r_start = (s + 1 < plan.strips_needed) ? 9 : 8;
                    for (int r = r_start; r <= 11; ++r) holes.push_back({col, r});
                }
                prev_bridge_col = col;
                prev_is_top = is_top;
                (void)prev_is_top;
            }
            next_col += (plan.strips_needed + 1) / 2 + std::max(1, col_stride);
        }
        net_free_holes[plan.net] = std::move(holes);
    }

    auto take_hole = [&](const std::string& net, int preferred_col, GridPos& out_pos) -> bool {
        std::string key = net;
        if (is_ground_net(net)) key = "0";
        else if (is_vcc_net(net)) key = "vcc";

        auto it = net_free_holes.find(key);
        if (it == net_free_holes.end() || it->second.empty()) {
            return false;
        }
        auto& pool = it->second;
        // For power rails, pick the free rail hole closest horizontally to preferred_col!
        std::size_t best_i = 0;
        if (preferred_col >= 0 && (key == "0" || key == "vcc")) {
            int best_d = std::numeric_limits<int>::max();
            for (std::size_t i = 0; i < pool.size(); ++i) {
                const int d = std::abs(pool[i].col - preferred_col);
                if (d < best_d) {
                    best_d = d;
                    best_i = i;
                }
            }
        }
        out_pos = pool[best_i];
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(best_i));
        return true;
    };

    // Place external terminals first
    for (const auto& ext : netlist.external_nets) {
        GridPos p{};
        if (!take_hole(ext, 2, p)) return false;
        board.add_terminal({ext, p});
    }

    // Place every component's pins (signal pins first so rail pins pick the closest column!)
    for (const auto& spec : netlist.components) {
        PlacedComponent placed{.id = spec.id, .type = spec.type, .value_label = spec.value_label, .pins = {}};
        placed.pins.resize(spec.pins.size());

        int anchor_col = -1;
        for (std::size_t i = 0; i < spec.pins.size(); ++i) {
            if (!is_ground_net(spec.pins[i].net_name) && !is_vcc_net(spec.pins[i].net_name)) {
                GridPos p{};
                if (!take_hole(spec.pins[i].net_name, -1, p)) return false;
                placed.pins[i] = {spec.pins[i].pin_name, spec.pins[i].net_name, p};
                anchor_col = p.col;
            }
        }
        for (std::size_t i = 0; i < spec.pins.size(); ++i) {
            if (is_ground_net(spec.pins[i].net_name) || is_vcc_net(spec.pins[i].net_name)) {
                GridPos p{};
                if (!take_hole(spec.pins[i].net_name, anchor_col, p)) return false;
                placed.pins[i] = {spec.pins[i].pin_name, spec.pins[i].net_name, p};
            }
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
            int col_spacing;
            std::uint32_t seed_offset;
        };
        const StripConfig configs[] = {
            {"Compact (Track-Cut Packed)", true, 1, 0},
            {"Standard (0 Cuts / 1 Strip per Net)", false, 1, 101},
            {"Easy-Solder (Spaced + Packed)", true, 2, 202},
        };
        for (const auto& cfg : configs) {
            LayoutCandidate cand;
            if (build_stripboard_variant(
                    netlist,
                    options.sa_iterations,
                    options.seed + cfg.seed_offset,
                    cfg.pack_cuts,
                    cfg.col_spacing,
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
            {"Compact Breadboard", 1, 0},
            {"Balanced Breadboard", 2, 101},
            {"Wide / Easy-Probe Breadboard", 3, 202},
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

    std::sort(candidates.begin(), candidates.end(), [](const LayoutCandidate& a, const LayoutCandidate& b) {
        return a.metrics.penalty_score < b.metrics.penalty_score;
    });

    if (static_cast<int>(candidates.size()) > target_count) {
        candidates.resize(static_cast<std::size_t>(target_count));
    }
    return candidates;
}

} // namespace tonegrid::layout
