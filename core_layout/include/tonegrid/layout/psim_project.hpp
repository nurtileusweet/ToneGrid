#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tonegrid/layout/board.hpp"

namespace tonegrid::layout {

struct PsimMeta {
    std::string name = "Untitled Pedal";
    std::string author = "ToneGrid User";
    std::string date = "2026-01-01";
    double supply_voltage = 9.0;
    std::string input_net = "in";
    std::string output_net = "out";
};

struct PsimComponent {
    std::string id;         // Unique designator: "R1", "C2", "U1", "VR1"
    std::string type;       // "R", "C", "Pot", "Diode", "OpAmp", "BJT", "JFET", "IC"
    std::string label;      // Display label (e.g. "R1" or "Drive")
    std::string value;      // Engineering string or model ("4.7k", "47nF", "1N4148", "TL072")
    std::string footprint;  // "AXIAL", "CERAMIC", "FILM", "ELECTROLYTIC", "DIP-8", "TO-92", "POT-3", ...
    std::vector<LayoutPinSpec> pins;

    // Optional electrical metadata preserved across edits and SPICE export
    std::string model;              // For Diode / OpAmp / BJT / JFET / IC
    std::string pot_taper = "linear"; // "linear" or "log"
    double pot_position = 0.5;
    std::string bjt_polarity = "NPN"; // "NPN" or "PNP"

    // Visual placement on board
    int x = 0;
    int y = 0;
    int rotation = 0; // 0, 90, 180, 270 degrees
    std::vector<PlacedPin> placed_pins;
};

struct PsimNet {
    std::string name;
    std::vector<std::string> pin_refs; // "R1.1", "C2.a", etc.
};

struct PsimLayout {
    bool has_layout = false;
    BoardType board_type = BoardType::Breadboard;
    int columns = 30;
    int rows = Board::kBreadboardRows;
    std::vector<GridPos> track_cuts;
    std::vector<Jumper> jumpers;
    std::vector<ExternalTerminal> terminals;
};

struct PsimProject {
    int format_version = 2;
    PsimMeta meta{};
    std::vector<PsimComponent> components;
    std::vector<PsimNet> nets;
    PsimLayout layout{};
};

// Parses engineering notation: "4.7k", "4k7", "47n", "47nF", "100u", "100uF", "1M", "1Meg", "470R", "220p", "10kΩ".
[[nodiscard]] bool parse_engineering_value(std::string_view text, double& out_value) noexcept;

// Pretty-formats a component value with Unicode Ω / µ symbols (e.g. "4.7 kΩ", "47 nF", "100 µF").
[[nodiscard]] std::string format_engineering_pretty(std::string_view type, double numeric_val);
[[nodiscard]] std::string format_value_pretty(std::string_view type, std::string_view raw_value);

// Infers a sensible default footprint from component type and value/model.
[[nodiscard]] std::string infer_default_footprint(std::string_view type, std::string_view raw_value);

// Rebuilds project.nets from project.components[].pins for clean .psim export.
void rebuild_psim_nets(PsimProject& project);

// Serializes a PsimProject to formatted JSON with 4 top-level sections: meta, components, nets, layout.
[[nodiscard]] std::string serialize_psim_json(const PsimProject& project);

// Deserializes either a .psim v2 JSON or a legacy SPICE netlist v1 JSON into PsimProject.
// Non-fatal warnings (e.g. unrecognized values or floating nets) are appended to out_warnings when provided.
[[nodiscard]] bool deserialize_psim_json(
    std::string_view json_text,
    PsimProject& out_project,
    std::string& out_error,
    std::vector<std::string>* out_warnings = nullptr);

// Exports a PsimProject to clean SPICE Netlist v1 JSON consumable by core_dsp::spice::SpiceProcessor.
[[nodiscard]] std::string psim_to_spice_json(const PsimProject& project);

// Converts PsimProject to LayoutNetlist for BOM & Auto-Router.
[[nodiscard]] LayoutNetlist psim_to_layout_netlist(const PsimProject& project);

// Reconstructs a Board directly from PsimProject::layout if layout.has_layout is true.
[[nodiscard]] std::optional<Board> psim_to_board(const PsimProject& project);

// Copies component coordinates, pin positions, jumpers, track cuts, and terminals from Board into PsimProject.
// When sync_electrical_nets is true, also updates PsimComponent::pins net names from the board's PlacedPins.
void sync_board_into_psim(
    PsimProject& project,
    const Board& board,
    bool sync_electrical_nets = false);

} // namespace tonegrid::layout
