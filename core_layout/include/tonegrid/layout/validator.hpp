#pragma once

#include <string>
#include <vector>

#include "tonegrid/layout/board.hpp"

namespace tonegrid::layout {

struct ShortCircuitIssue {
    std::string net_a;
    std::string net_b;
    int island_id = -1;
};

struct OpenCircuitIssue {
    std::string net_name;
    int disconnected_island_count = 0;
};

struct ValidationResult {
    bool valid = false;

    std::vector<ShortCircuitIssue> short_circuits;
    std::vector<OpenCircuitIssue> open_circuits;
    std::vector<std::string> placement_errors;

    // Electrical connectivity maps (size = columns * rows):
    //   hole_island_id[idx] = canonical electrical island root (-1 if track cut)
    //   hole_net_name[idx]  = assigned logical net name ("" if unused, "SHORT" if shorted)
    std::vector<int> hole_island_id;
    std::vector<std::string> hole_net_name;
};

// Verifies physical placement rules, electrical equivalence with LayoutNetlist,
// and absence of short circuits (KZ) or broken/open nets.
[[nodiscard]] ValidationResult validate_layout(
    const Board& board,
    const LayoutNetlist& netlist);

// Extracts electrical nets directly from the physical board (copper strips, cuts,
// breadboard columns/rails, jumpers, and external terminals), updates each PlacedPin::net_name
// in-place, and returns hole connectivity maps + any physical collisions or rail shorts.
[[nodiscard]] ValidationResult extract_physical_nets(Board& board);

} // namespace tonegrid::layout
