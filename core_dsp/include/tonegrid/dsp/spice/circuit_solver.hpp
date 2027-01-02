#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::dsp::spice {

// Time-domain Modified Nodal Analysis (MNA) solver supporting Resistors, Potentiometers,
// and Capacitors discretized with the trapezoidal companion model (44.1 / 48 kHz real-time safe).
class CircuitSolver {
public:
    CircuitSolver();
    ~CircuitSolver();

    CircuitSolver(CircuitSolver&&) noexcept;
    CircuitSolver& operator=(CircuitSolver&&) noexcept;
    CircuitSolver(const CircuitSolver&) = delete;
    CircuitSolver& operator=(const CircuitSolver&) = delete;

    // Builds and factorizes the reactive MNA system for a given sample rate.
    [[nodiscard]] bool build(
        const CircuitNetlist& netlist,
        double sample_rate,
        std::string& out_error);

    // Resets all reactive element states (capacitor voltages and currents) to zero.
    void reset_state() noexcept;

    // Updates a potentiometer position (0.0 .. 1.0) and re-factorizes in-place without heap allocation.
    bool set_pot_position(std::size_t pot_index, double position) noexcept;

    // Dying Battery / Voltage Sag control (zero heap allocations):
    // `volts_on_9v_scale` scales nominal supply voltage (9.0 = 100%, 5.5 = starving battery, 18.0 = headroom boost).
    // `sag_resistance_ohms` (0..250 Ohms) simulates internal battery impedance sag under signal load.
    void set_battery_voltage(double volts_on_9v_scale, double sag_resistance_ohms = 0.0) noexcept;

    // Advances the circuit by one sample at sample_rate (strictly allocation-free and lock-free).
    [[nodiscard]] double process_sample(double input_voltage) noexcept;

    [[nodiscard]] double node_voltage(NodeId node_id) const noexcept;
    [[nodiscard]] std::size_t node_count() const noexcept;
    [[nodiscard]] bool is_ready() const noexcept;
    [[nodiscard]] bool is_nonlinear() const noexcept;
    [[nodiscard]] double sample_rate() const noexcept;
    [[nodiscard]] std::size_t potentiometer_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tonegrid::dsp::spice
