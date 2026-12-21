#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tonegrid::layout {

enum class BoardType : std::uint8_t {
    Stripboard = 0,
    Breadboard = 1,
};

struct BoardDimensions {
    int columns = 20;
    int rows = 10;
};

struct GridPos {
    int col = 0;
    int row = 0;

    [[nodiscard]] bool operator==(const GridPos& other) const noexcept = default;
};

struct Jumper {
    GridPos a{};
    GridPos b{};
};

struct PlacedPin {
    std::string pin_name;
    std::string net_name;
    GridPos pos{};
};

struct PlacedComponent {
    std::string id;
    std::string type;
    std::string value_label;
    std::vector<PlacedPin> pins;
    int rotation = 0; // 0, 90, 180, 270 degrees
};

struct ExternalTerminal {
    std::string net_name;
    GridPos pos{};
};

// Lightweight layout-only netlist view (keeps core_layout decoupled from core_dsp/Eigen).
struct LayoutPinSpec {
    std::string pin_name;
    std::string net_name;
};

struct LayoutComponentSpec {
    std::string id;
    std::string type;
    std::string value_label;
    std::vector<LayoutPinSpec> pins;
};

struct LayoutNetlist {
    std::string name;
    std::vector<LayoutComponentSpec> components;
    std::vector<std::string> external_nets; // e.g. "in", "out", "0", optional "vcc"
};

class Board {
public:
    Board() = default;
    Board(BoardType type, BoardDimensions dimensions);

    [[nodiscard]] static Board create_stripboard(int columns, int rows);
    [[nodiscard]] static Board create_breadboard(int columns = 30);

    [[nodiscard]] BoardType type() const noexcept { return type_; }
    [[nodiscard]] BoardDimensions dimensions() const noexcept { return dimensions_; }
    [[nodiscard]] bool in_bounds(GridPos p) const noexcept;
    [[nodiscard]] int hole_index(GridPos p) const noexcept;
    [[nodiscard]] GridPos pos_from_index(int index) const noexcept;

    [[nodiscard]] bool has_track_cut(GridPos p) const noexcept;
    void add_track_cut(GridPos p);
    void remove_track_cut(GridPos p);
    void toggle_track_cut(GridPos p);
    void clear_track_cuts();

    void add_jumper(GridPos a, GridPos b);
    bool remove_jumper_at(GridPos p);
    void add_component(PlacedComponent component);
    bool remove_component(std::string_view component_id);
    PlacedComponent* find_component_mut(std::string_view component_id) noexcept;
    void add_terminal(ExternalTerminal terminal);

    [[nodiscard]] const std::vector<GridPos>& track_cuts() const noexcept { return track_cuts_; }
    [[nodiscard]] const std::vector<Jumper>& jumpers() const noexcept { return jumpers_; }
    [[nodiscard]] const std::vector<PlacedComponent>& components() const noexcept { return components_; }
    [[nodiscard]] const std::vector<ExternalTerminal>& terminals() const noexcept { return terminals_; }
    [[nodiscard]] std::vector<PlacedComponent>& components_mut() noexcept { return components_; }
    [[nodiscard]] std::vector<ExternalTerminal>& terminals_mut() noexcept { return terminals_; }

    // Breadboard structural helpers (14-row standard layout:
    //   row 0: Top +, row 1: Top -, rows 2..6: Top 5-pin strip,
    //   rows 7..11: Bottom 5-pin strip, row 12: Bottom +, row 13: Bottom -).
    static constexpr int kBreadboardRows = 14;
    [[nodiscard]] static bool is_breadboard_power_rail(int row) noexcept;
    [[nodiscard]] static bool is_breadboard_top_strip(int row) noexcept;
    [[nodiscard]] static bool is_breadboard_bottom_strip(int row) noexcept;

    [[nodiscard]] static constexpr std::string_view module_name() noexcept {
        return "core_layout";
    }

private:
    BoardType type_ = BoardType::Stripboard;
    BoardDimensions dimensions_{20, 10};
    std::vector<GridPos> track_cuts_;
    std::vector<Jumper> jumpers_;
    std::vector<PlacedComponent> components_;
    std::vector<ExternalTerminal> terminals_;
};

} // namespace tonegrid::layout
