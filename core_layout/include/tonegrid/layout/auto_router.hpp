#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tonegrid/layout/board.hpp"
#include "tonegrid/layout/validator.hpp"

namespace tonegrid::layout {

struct LayoutMetrics {
    int used_columns = 0;
    int used_rows = 0;
    int board_area = 0;
    int track_cuts = 0;
    int jumpers = 0;
    int total_leg_span = 0;
    int max_leg_span = 0;
    double penalty_score = 0.0;
};

struct LayoutCandidate {
    std::string variant_label;
    Board board;
    ValidationResult validation;
    LayoutMetrics metrics;
};

enum class StripboardStyle : std::uint8_t {
    Auto = 0,          // Generate multiple variants and pick lowest penalty
    CompactPacked = 1, // Pack non-overlapping nets with track cuts (minimal rows)
    AllNetsNoCuts = 2, // 1 dedicated copper strip per net (uses more rows, 0 track cuts)
    LongSpaced = 3,    // Extended horizontal length (2x spacing, easy to read & solder)
    LargeBoard = 4,    // Generous multi-row + extended-length stripboard
};

struct AutoRouteOptions {
    BoardType board_type = BoardType::Stripboard;
    StripboardStyle stripboard_style = StripboardStyle::Auto;
    int min_columns = 0; // Optional minimum stripboard width (columns)
    int min_rows = 0;    // Optional minimum stripboard height (rows)
    int max_candidates = 3;
    int sa_iterations = 1200;
    std::uint32_t seed = 1337;
};

// Generates 1..max_candidates compact, validated Stripboard or Breadboard layouts
// using Simulated Annealing and a multi-term penalty function (jumpers, leg spans, cuts, area).
// Every returned candidate is guaranteed to pass validate_layout() with 0 shorts and 0 opens.
[[nodiscard]] std::vector<LayoutCandidate> auto_route_netlist(
    const LayoutNetlist& netlist,
    const AutoRouteOptions& options = {});

} // namespace tonegrid::layout
