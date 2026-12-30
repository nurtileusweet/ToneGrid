#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tonegrid::dsp::spice {

using NodeId = std::uint32_t;
inline constexpr NodeId kGroundNodeId = 0;

enum class ComponentType : std::uint8_t {
    Resistor,
    Capacitor,
    Potentiometer,
    Diode,
    OpAmp,
    Bjt,
    Jfet,
    Triode,
};

enum class BjtPolarity : std::uint8_t {
    Npn,
    Pnp,
};

enum class PotTaper : std::uint8_t {
    Linear,
    Logarithmic,
};

struct PinBinding {
    std::string pin_name;
    NodeId node = kGroundNodeId;
};

struct DiodeParams {
    std::string model = "1N4148";
    double saturation_current = 2.52e-9; // Is (A)
    double ideality_factor = 1.752;      // N
};

struct OpAmpParams {
    std::string model = "TL072";
    double open_loop_gain = 1.0e5;
    double rail_voltage = 3.5;      // Symmetric swing limit (e.g., ~+/-3.5V on 9V single supply)
    double output_impedance = 50.0; // Ohms (50-80 for op-amps, 8 for LM386 power amp)
    double input_impedance = 1.0e9; // Ohms (1e9..1e12 for op-amps, 50k for LM386)
    bool is_lm386 = false;
    bool is_dual_dip8 = false;
};

struct BjtParams {
    std::string model = "2N3904";
    BjtPolarity polarity = BjtPolarity::Npn;
    double beta_f = 200.0;
    double beta_r = 2.0;
    double saturation_current = 1.0e-14;
};

struct JfetParams {
    std::string model = "J201";
    double pinch_off_voltage = -1.5; // Vp < 0 for N-channel JFET
    double idss = 0.002;             // Zero-bias drain saturation current (A)
    double lambda = 0.02;            // Channel-length modulation (1/V)
};

// Norman Koren Vacuum Tube Triode physical model parameters.
struct TriodeParams {
    std::string model = "12AX7";
    double mu = 100.0;   // Amplification factor
    double ex = 1.4;     // Space-charge exponent
    double kg1 = 1060.0; // Plate current scaling
    double kp = 600.0;   // Knee sharpness
    double kvb = 300.0;  // Knee voltage^2 parameter
    double vct = 0.5;    // Contact potential offset (V)
};

struct PotParams {
    std::string label;
    PotTaper taper = PotTaper::Linear;
    double position = 0.5; // Normalized 0.0 (CCW) .. 1.0 (CW)
};

struct Component {
    std::string id;
    ComponentType type = ComponentType::Resistor;
    double value = 0.0; // Ohms for R/Pot, Farads for C, 0 for active/nonlinear parts
    std::vector<PinBinding> pins;

    // Type-specific optional parameters
    PotParams pot{};
    DiodeParams diode{};
    OpAmpParams opamp{};
    BjtParams bjt{};
    JfetParams jfet{};
    TriodeParams triode{};

    [[nodiscard]] std::optional<NodeId> pin_node(std::string_view pin_name) const noexcept;
};

struct NodeConnection {
    std::size_t component_index = 0;
    std::string pin_name;
};

struct CircuitNode {
    NodeId id = kGroundNodeId;
    std::string name;
    std::vector<NodeConnection> connections;
};

struct CircuitNetlist {
    int format_version = 1;
    std::string name;
    double supply_voltage = 9.0;

    NodeId input_node = kGroundNodeId;
    NodeId output_node = kGroundNodeId;

    // Index 0 is ALWAYS canonical ground ("0").
    std::vector<CircuitNode> nodes;
    std::unordered_map<std::string, NodeId> node_name_to_id;
    std::vector<Component> components;

    [[nodiscard]] std::size_t non_ground_node_count() const noexcept {
        return nodes.empty() ? 0 : (nodes.size() - 1);
    }

    [[nodiscard]] std::optional<NodeId> find_node(std::string_view node_name) const noexcept;
    [[nodiscard]] const Component* find_component(std::string_view component_id) const noexcept;
    [[nodiscard]] std::vector<std::size_t> potentiometer_indices() const;
};

// Parses numeric strings with optional SI suffixes ("10k", "4k7", "47n", "100p", "2.2M", "470R").
[[nodiscard]] bool parse_engineering_value(std::string_view text, double& out_value) noexcept;

// Parses a JSON netlist string and builds a validated CircuitNetlist node graph.
[[nodiscard]] bool parse_netlist_json(
    std::string_view json_text,
    CircuitNetlist& out_netlist,
    std::string& out_error);

// Reads a JSON netlist file from disk and builds a validated CircuitNetlist node graph.
[[nodiscard]] bool parse_netlist_file(
    const std::filesystem::path& file_path,
    CircuitNetlist& out_netlist,
    std::string& out_error);

} // namespace tonegrid::dsp::spice
