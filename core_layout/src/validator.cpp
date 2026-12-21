#include "tonegrid/layout/validator.hpp"

#include <algorithm>
#include <numeric>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace tonegrid::layout {

namespace {

class DisjointSet {
public:
    explicit DisjointSet(int n) : parent_(static_cast<std::size_t>(n)) {
        std::iota(parent_.begin(), parent_.end(), 0);
    }

    int find(int x) {
        while (parent_[static_cast<std::size_t>(x)] != x) {
            int& p = parent_[static_cast<std::size_t>(x)];
            p = parent_[static_cast<std::size_t>(p)];
            x = p;
        }
        return x;
    }

    void unite(int a, int b) {
        const int ra = find(a);
        const int rb = find(b);
        if (ra != rb) {
            parent_[static_cast<std::size_t>(rb)] = ra;
        }
    }

private:
    std::vector<int> parent_;
};

} // namespace

ValidationResult validate_layout(const Board& board, const LayoutNetlist& netlist) {
    ValidationResult result{};

    const auto dims = board.dimensions();
    const int total_holes = dims.columns * dims.rows;
    if (total_holes <= 0) {
        result.placement_errors.push_back("Board has invalid dimensions.");
        return result;
    }

    DisjointSet dsu(total_holes);
    std::vector<bool> is_cut(static_cast<std::size_t>(total_holes), false);

    // 1. Mark stripboard track cuts
    if (board.type() == BoardType::Stripboard) {
        for (const auto& cut : board.track_cuts()) {
            if (!board.in_bounds(cut)) {
                result.placement_errors.push_back("Track cut is out of board bounds.");
                continue;
            }
            is_cut[static_cast<std::size_t>(board.hole_index(cut))] = true;
        }

        // Connect adjacent non-cut holes along each horizontal copper strip
        for (int r = 0; r < dims.rows; ++r) {
            for (int c = 0; c + 1 < dims.columns; ++c) {
                const int idx0 = board.hole_index({c, r});
                const int idx1 = board.hole_index({c + 1, r});
                if (!is_cut[static_cast<std::size_t>(idx0)] &&
                    !is_cut[static_cast<std::size_t>(idx1)]) {
                    dsu.unite(idx0, idx1);
                }
            }
        }
    } else {
        // Breadboard: horizontal power rails (rows 0, 1, 12, 13) + vertical 5-pin strips (2..6 and 7..11)
        for (int r : {0, 1, 12, 13}) {
            if (r < dims.rows) {
                for (int c = 0; c + 1 < dims.columns; ++c) {
                    dsu.unite(board.hole_index({c, r}), board.hole_index({c + 1, r}));
                }
            }
        }
        for (int c = 0; c < dims.columns; ++c) {
            for (int r = 2; r < 6 && r + 1 < dims.rows; ++r) {
                dsu.unite(board.hole_index({c, r}), board.hole_index({c, r + 1}));
            }
            for (int r = 7; r < 11 && r + 1 < dims.rows; ++r) {
                dsu.unite(board.hole_index({c, r}), board.hole_index({c, r + 1}));
            }
        }
    }

    // Track hole occupancy (no two pins/jumpers/terminals can occupy the same physical hole)
    std::vector<std::string> hole_occupant(static_cast<std::size_t>(total_holes));
    auto claim_hole = [&](GridPos p, const std::string& who) -> bool {
        if (!board.in_bounds(p)) {
            result.placement_errors.push_back(who + " is out of board bounds.");
            return false;
        }
        const int idx = board.hole_index(p);
        if (is_cut[static_cast<std::size_t>(idx)]) {
            result.placement_errors.push_back(who + " is placed on a track cut.");
            return false;
        }
        if (!hole_occupant[static_cast<std::size_t>(idx)].empty()) {
            result.placement_errors.push_back(
                "Hole collision between " + hole_occupant[static_cast<std::size_t>(idx)] +
                " and " + who + ".");
            return false;
        }
        hole_occupant[static_cast<std::size_t>(idx)] = who;
        return true;
    };

    // 2. Apply jumpers
    for (std::size_t i = 0; i < board.jumpers().size(); ++i) {
        const auto& j = board.jumpers()[i];
        const std::string j_name = "Jumper #" + std::to_string(i + 1);
        const bool ok_a = claim_hole(j.a, j_name + " (A)");
        const bool ok_b = claim_hole(j.b, j_name + " (B)");
        if (ok_a && ok_b) {
            dsu.unite(board.hole_index(j.a), board.hole_index(j.b));
        }
    }

    // 3. Build island -> nets and net -> islands maps from placed components & external terminals
    std::unordered_map<int, std::set<std::string>> island_to_nets;
    std::unordered_map<std::string, std::set<int>> net_to_islands;

    // Index expected netlist components & pins
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> expected_pins;
    for (const auto& c : netlist.components) {
        auto& pin_map = expected_pins[c.id];
        for (const auto& p : c.pins) {
            pin_map[p.pin_name] = p.net_name;
        }
    }

    std::unordered_set<std::string> placed_comp_ids;
    for (const auto& comp : board.components()) {
        if (!placed_comp_ids.insert(comp.id).second) {
            result.placement_errors.push_back("Duplicate placed component '" + comp.id + "'.");
            continue;
        }
        const auto exp_it = expected_pins.find(comp.id);
        if (exp_it == expected_pins.end()) {
            result.placement_errors.push_back("Unexpected component '" + comp.id + "' not in netlist.");
            continue;
        }

        std::unordered_set<std::string> placed_pin_names;
        for (const auto& pin : comp.pins) {
            const std::string who = comp.id + "." + pin.pin_name;
            if (!placed_pin_names.insert(pin.pin_name).second) {
                result.placement_errors.push_back("Duplicate pin placement: " + who);
                continue;
            }
            const auto net_it = exp_it->second.find(pin.pin_name);
            if (net_it == exp_it->second.end()) {
                result.placement_errors.push_back("Unexpected pin '" + who + "' not in netlist.");
                continue;
            }
            if (!claim_hole(pin.pos, who)) {
                continue;
            }
            const std::string& logical_net = net_it->second;
            const int root = dsu.find(board.hole_index(pin.pos));
            island_to_nets[root].insert(logical_net);
            net_to_islands[logical_net].insert(root);
        }

        for (const auto& [req_pin, _] : exp_it->second) {
            if (!placed_pin_names.contains(req_pin)) {
                result.placement_errors.push_back(
                    "Missing pin placement: " + comp.id + "." + req_pin);
            }
        }
    }

    for (const auto& c : netlist.components) {
        if (!placed_comp_ids.contains(c.id)) {
            result.placement_errors.push_back("Missing component placement: " + c.id);
        }
    }

    // External terminals (in, out, 0, vcc)
    std::unordered_set<std::string> placed_terminals;
    for (const auto& term : board.terminals()) {
        if (!claim_hole(term.pos, "Terminal(" + term.net_name + ")")) {
            continue;
        }
        placed_terminals.insert(term.net_name);
        const int root = dsu.find(board.hole_index(term.pos));
        island_to_nets[root].insert(term.net_name);
        net_to_islands[term.net_name].insert(root);
    }
    for (const auto& req_net : netlist.external_nets) {
        if (!placed_terminals.contains(req_net)) {
            result.placement_errors.push_back("Missing external terminal for net '" + req_net + "'.");
        }
    }

    // 4. Detect Short Circuits (any single island touching >= 2 distinct logical nets)
    for (const auto& [root, nets] : island_to_nets) {
        if (nets.size() > 1) {
            auto it = nets.begin();
            const std::string first = *it++;
            for (; it != nets.end(); ++it) {
                result.short_circuits.push_back(ShortCircuitIssue{
                    .net_a = first,
                    .net_b = *it,
                    .island_id = root,
                });
            }
        }
    }

    // 5. Detect Open Circuits (any logical net split across >= 2 disconnected islands)
    for (const auto& [net_name, islands] : net_to_islands) {
        if (islands.size() > 1) {
            result.open_circuits.push_back(OpenCircuitIssue{
                .net_name = net_name,
                .disconnected_island_count = static_cast<int>(islands.size()),
            });
        }
    }

    // 6. Populate per-hole electrical maps for interactive UI highlighting (Step 4.2)
    result.hole_island_id.assign(static_cast<std::size_t>(total_holes), -1);
    result.hole_net_name.assign(static_cast<std::size_t>(total_holes), {});
    for (int idx = 0; idx < total_holes; ++idx) {
        if (is_cut[static_cast<std::size_t>(idx)]) {
            continue;
        }
        const int root = dsu.find(idx);
        result.hole_island_id[static_cast<std::size_t>(idx)] = root;
        const auto it = island_to_nets.find(root);
        if (it != island_to_nets.end() && !it->second.empty()) {
            result.hole_net_name[static_cast<std::size_t>(idx)] =
                (it->second.size() == 1) ? *it->second.begin() : "SHORT";
        }
    }

    result.valid = result.placement_errors.empty() &&
                   result.short_circuits.empty() &&
                   result.open_circuits.empty();
    return result;
}

ValidationResult extract_physical_nets(Board& board) {
    ValidationResult result{};

    const auto dims = board.dimensions();
    const int total_holes = dims.columns * dims.rows;
    if (total_holes <= 0) {
        result.placement_errors.push_back("Board has invalid dimensions.");
        return result;
    }

    DisjointSet dsu(total_holes);
    std::vector<bool> is_cut(static_cast<std::size_t>(total_holes), false);

    if (board.type() == BoardType::Stripboard) {
        for (const auto& cut : board.track_cuts()) {
            if (board.in_bounds(cut)) {
                is_cut[static_cast<std::size_t>(board.hole_index(cut))] = true;
            }
        }
        for (int r = 0; r < dims.rows; ++r) {
            for (int c = 0; c + 1 < dims.columns; ++c) {
                const int idx0 = board.hole_index({c, r});
                const int idx1 = board.hole_index({c + 1, r});
                if (!is_cut[static_cast<std::size_t>(idx0)] &&
                    !is_cut[static_cast<std::size_t>(idx1)]) {
                    dsu.unite(idx0, idx1);
                }
            }
        }
    } else {
        for (int r : {0, 1, 12, 13}) {
            if (r < dims.rows) {
                for (int c = 0; c + 1 < dims.columns; ++c) {
                    dsu.unite(board.hole_index({c, r}), board.hole_index({c + 1, r}));
                }
            }
        }
        for (int c = 0; c < dims.columns; ++c) {
            for (int r = 2; r < 6 && r + 1 < dims.rows; ++r) {
                dsu.unite(board.hole_index({c, r}), board.hole_index({c, r + 1}));
            }
            for (int r = 7; r < 11 && r + 1 < dims.rows; ++r) {
                dsu.unite(board.hole_index({c, r}), board.hole_index({c, r + 1}));
            }
        }
    }

    std::vector<std::string> hole_occupant(static_cast<std::size_t>(total_holes));
    auto claim = [&](GridPos p, const std::string& who) -> bool {
        if (!board.in_bounds(p)) {
            result.placement_errors.push_back(who + " is out of board bounds.");
            return false;
        }
        const int idx = board.hole_index(p);
        if (is_cut[static_cast<std::size_t>(idx)]) {
            result.placement_errors.push_back(who + " is placed on a track cut.");
            return false;
        }
        if (!hole_occupant[static_cast<std::size_t>(idx)].empty()) {
            result.placement_errors.push_back(
                "Hole collision between " + hole_occupant[static_cast<std::size_t>(idx)] +
                " and " + who + ".");
            return false;
        }
        hole_occupant[static_cast<std::size_t>(idx)] = who;
        return true;
    };

    for (std::size_t i = 0; i < board.jumpers().size(); ++i) {
        const auto& j = board.jumpers()[i];
        const std::string j_name = "Jumper #" + std::to_string(i + 1);
        const bool ok_a = claim(j.a, j_name + " (A)");
        const bool ok_b = claim(j.b, j_name + " (B)");
        if (ok_a && ok_b) {
            dsu.unite(board.hole_index(j.a), board.hole_index(j.b));
        }
    }

    // Map islands touched by external terminals first (detect shorts between distinct external nets)
    std::unordered_map<int, std::set<std::string>> island_ext_nets;
    for (const auto& term : board.terminals()) {
        if (claim(term.pos, "Terminal(" + term.net_name + ")")) {
            const int root = dsu.find(board.hole_index(term.pos));
            island_ext_nets[root].insert(term.net_name);
        }
    }

    std::unordered_map<int, std::string> island_net_name;
    for (const auto& [root, nets] : island_ext_nets) {
        if (nets.size() > 1) {
            auto it = nets.begin();
            const std::string first = *it++;
            for (; it != nets.end(); ++it) {
                result.short_circuits.push_back(ShortCircuitIssue{
                    .net_a = first,
                    .net_b = *it,
                    .island_id = root,
                });
            }
            island_net_name[root] = "SHORT";
        } else if (!nets.empty()) {
            island_net_name[root] = *nets.begin();
        }
    }

    // Assign deterministic names ("n1", "n2", ...) to all other islands touched by component pins
    int next_node_idx = 1;
    for (auto& comp : board.components_mut()) {
        for (auto& pin : comp.pins) {
            const std::string who = comp.id + "." + pin.pin_name;
            if (!claim(pin.pos, who)) {
                continue;
            }
            const int root = dsu.find(board.hole_index(pin.pos));
            auto it = island_net_name.find(root);
            if (it == island_net_name.end()) {
                const std::string auto_name = "n" + std::to_string(next_node_idx++);
                island_net_name[root] = auto_name;
                pin.net_name = auto_name;
            } else {
                pin.net_name = it->second;
            }
        }
    }

    result.hole_island_id.assign(static_cast<std::size_t>(total_holes), -1);
    result.hole_net_name.assign(static_cast<std::size_t>(total_holes), {});
    for (int idx = 0; idx < total_holes; ++idx) {
        if (is_cut[static_cast<std::size_t>(idx)]) {
            continue;
        }
        const int root = dsu.find(idx);
        result.hole_island_id[static_cast<std::size_t>(idx)] = root;
        const auto it = island_net_name.find(root);
        if (it != island_net_name.end()) {
            result.hole_net_name[static_cast<std::size_t>(idx)] = it->second;
        }
    }

    result.valid = result.placement_errors.empty() && result.short_circuits.empty();
    return result;
}

} // namespace tonegrid::layout
