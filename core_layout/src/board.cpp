#include "tonegrid/layout/board.hpp"

#include <algorithm>

namespace tonegrid::layout {

Board::Board(BoardType type, BoardDimensions dimensions)
    : type_(type), dimensions_(dimensions) {
    if (type_ == BoardType::Breadboard) {
        dimensions_.rows = kBreadboardRows;
    }
    dimensions_.columns = std::max(1, dimensions_.columns);
    dimensions_.rows = std::max(1, dimensions_.rows);
}

Board Board::create_stripboard(int columns, int rows) {
    return Board(BoardType::Stripboard, BoardDimensions{.columns = columns, .rows = rows});
}

Board Board::create_breadboard(int columns) {
    return Board(BoardType::Breadboard, BoardDimensions{.columns = columns, .rows = kBreadboardRows});
}

bool Board::in_bounds(GridPos p) const noexcept {
    return p.col >= 0 && p.col < dimensions_.columns &&
           p.row >= 0 && p.row < dimensions_.rows;
}

int Board::hole_index(GridPos p) const noexcept {
    return p.row * dimensions_.columns + p.col;
}

GridPos Board::pos_from_index(int index) const noexcept {
    if (dimensions_.columns <= 0) {
        return {};
    }
    return GridPos{
        .col = index % dimensions_.columns,
        .row = index / dimensions_.columns,
    };
}

bool Board::has_track_cut(GridPos p) const noexcept {
    return std::find(track_cuts_.begin(), track_cuts_.end(), p) != track_cuts_.end();
}

void Board::add_track_cut(GridPos p) {
    if (type_ == BoardType::Stripboard && in_bounds(p) && !has_track_cut(p)) {
        track_cuts_.push_back(p);
    }
}

void Board::remove_track_cut(GridPos p) {
    track_cuts_.erase(std::remove(track_cuts_.begin(), track_cuts_.end(), p), track_cuts_.end());
}

void Board::toggle_track_cut(GridPos p) {
    if (type_ != BoardType::Stripboard || !in_bounds(p)) return;
    if (has_track_cut(p)) {
        remove_track_cut(p);
    } else {
        add_track_cut(p);
    }
}

void Board::clear_track_cuts() {
    track_cuts_.clear();
}

void Board::add_jumper(GridPos a, GridPos b) {
    jumpers_.push_back(Jumper{.a = a, .b = b});
}

bool Board::remove_jumper_at(GridPos p) {
    const auto old_size = jumpers_.size();
    jumpers_.erase(
        std::remove_if(jumpers_.begin(), jumpers_.end(), [&](const Jumper& j) {
            return j.a == p || j.b == p;
        }),
        jumpers_.end());
    return jumpers_.size() != old_size;
}

void Board::add_component(PlacedComponent component) {
    components_.push_back(std::move(component));
}

bool Board::remove_component(std::string_view component_id) {
    const auto old_size = components_.size();
    components_.erase(
        std::remove_if(components_.begin(), components_.end(), [&](const PlacedComponent& c) {
            return c.id == component_id;
        }),
        components_.end());
    return components_.size() != old_size;
}

PlacedComponent* Board::find_component_mut(std::string_view component_id) noexcept {
    for (auto& c : components_) {
        if (c.id == component_id) {
            return &c;
        }
    }
    return nullptr;
}

void Board::add_terminal(ExternalTerminal terminal) {
    terminals_.push_back(std::move(terminal));
}

bool Board::is_breadboard_power_rail(int row) noexcept {
    return row == 0 || row == 1 || row == 12 || row == 13;
}

bool Board::is_breadboard_top_strip(int row) noexcept {
    return row >= 2 && row <= 6;
}

bool Board::is_breadboard_bottom_strip(int row) noexcept {
    return row >= 7 && row <= 11;
}

} // namespace tonegrid::layout
