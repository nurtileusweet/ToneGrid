#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::dsp::spice {

// Linear Modified Nodal Analysis (MNA) solver backed by Eigen (Pimpl keeps Eigen private).
// Solves G*v + B*i_s = 0, B^T*v = V_in for resistive networks (R and Potentiometer dividers).
class LinearMnaSolver {
public:
    LinearMnaSolver();
    ~LinearMnaSolver();

    LinearMnaSolver(LinearMnaSolver&&) noexcept;
    LinearMnaSolver& operator=(LinearMnaSolver&&) noexcept;
    LinearMnaSolver(const LinearMnaSolver&) = delete;
    LinearMnaSolver& operator=(const LinearMnaSolver&) = delete;

    // Builds and factorizes the MNA system from a validated CircuitNetlist.
    [[nodiscard]] bool build(const CircuitNetlist& netlist, std::string& out_error);

    // Updates a potentiometer position (0.0 .. 1.0) by index in potentiometer_indices()
    // and re-factorizes the MNA matrix without re-parsing JSON.
    [[nodiscard]] bool set_pot_position(std::size_t pot_index, double position);

    // Solves for all node voltages given input voltage V_in (real-time safe: zero heap allocations).
    // Returns voltage at output_node (or 0.0 if solver is not built).
    [[nodiscard]] double solve_output(double input_voltage) noexcept;

    // Returns the solved voltage of any node from the most recent solve_output() call.
    [[nodiscard]] double node_voltage(NodeId node_id) const noexcept;

    // Returns the solved input source current from the most recent solve_output() call.
    [[nodiscard]] double input_source_current() const noexcept;

    [[nodiscard]] bool is_ready() const noexcept;
    [[nodiscard]] std::size_t matrix_size() const noexcept;
    [[nodiscard]] std::size_t potentiometer_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tonegrid::dsp::spice
