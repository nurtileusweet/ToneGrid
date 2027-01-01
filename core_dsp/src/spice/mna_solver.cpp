#include "tonegrid/dsp/spice/mna_solver.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <Eigen/Dense>

namespace tonegrid::dsp::spice {

namespace {

constexpr double kGmin = 1.0e-12;         // 1 TOhm leak to ground for floating-node stability
constexpr double kMinPotResistance = 1.0e-3; // 1 mOhm floor so wiper at 0% or 100% stays non-singular

struct ResistorBranch {
    NodeId node_a = kGroundNodeId;
    NodeId node_b = kGroundNodeId;
    double conductance = 0.0;
};

struct PotBranch {
    NodeId node_cw = kGroundNodeId;
    NodeId node_wiper = kGroundNodeId;
    NodeId node_ccw = kGroundNodeId;
    double total_resistance = 10000.0;
    PotTaper taper = PotTaper::Linear;
    double position = 0.5;
};

[[nodiscard]] double effective_pot_ratio(double position, PotTaper taper) noexcept {
    const double p = std::clamp(position, 0.0, 1.0);
    if (taper == PotTaper::Logarithmic) {
        // Standard smooth audio taper (approx 15% resistance at 50% rotation)
        return (std::pow(10.0, p) - 1.0) / 9.0;
    }
    return p;
}

void stamp_conductance(Eigen::MatrixXd& matrix, NodeId a, NodeId b, double g) noexcept {
    if (a == b || !(g > 0.0) || !std::isfinite(g)) {
        return;
    }
    if (a != kGroundNodeId) {
        const Eigen::Index ia = static_cast<Eigen::Index>(a - 1);
        matrix(ia, ia) += g;
    }
    if (b != kGroundNodeId) {
        const Eigen::Index ib = static_cast<Eigen::Index>(b - 1);
        matrix(ib, ib) += g;
    }
    if (a != kGroundNodeId && b != kGroundNodeId) {
        const Eigen::Index ia = static_cast<Eigen::Index>(a - 1);
        const Eigen::Index ib = static_cast<Eigen::Index>(b - 1);
        matrix(ia, ib) -= g;
        matrix(ib, ia) -= g;
    }
}

} // namespace

struct LinearMnaSolver::Impl {
    bool ready = false;
    std::size_t non_ground_nodes = 0;
    std::size_t system_size = 0;

    NodeId input_node = kGroundNodeId;
    NodeId output_node = kGroundNodeId;

    std::vector<ResistorBranch> resistors;
    std::vector<PotBranch> pots;

    Eigen::MatrixXd mna_matrix;
    Eigen::PartialPivLU<Eigen::MatrixXd> lu;
    Eigen::VectorXd rhs;
    Eigen::VectorXd solution;

    bool assemble_and_factorize(std::string* out_error) {
        mna_matrix.setZero();

        // 1. Gmin stabilizer on all non-ground nodes
        for (std::size_t i = 0; i < non_ground_nodes; ++i) {
            const auto idx = static_cast<Eigen::Index>(i);
            mna_matrix(idx, idx) += kGmin;
        }

        // 2. Stamp fixed resistors
        for (const auto& r : resistors) {
            stamp_conductance(mna_matrix, r.node_a, r.node_b, r.conductance);
        }

        // 3. Stamp potentiometers as two series resistances (cw-wiper and wiper-ccw)
        for (const auto& pot : pots) {
            const double ratio = effective_pot_ratio(pot.position, pot.taper);
            const double r_bottom = std::max(kMinPotResistance, pot.total_resistance * ratio);
            const double r_top = std::max(kMinPotResistance, pot.total_resistance * (1.0 - ratio));
            stamp_conductance(mna_matrix, pot.node_cw, pot.node_wiper, 1.0 / r_top);
            stamp_conductance(mna_matrix, pot.node_wiper, pot.node_ccw, 1.0 / r_bottom);
        }

        // 4. Stamp ideal input voltage source V_in at input_node (branch index = non_ground_nodes)
        const Eigen::Index in_idx = static_cast<Eigen::Index>(input_node - 1);
        const Eigen::Index src_idx = static_cast<Eigen::Index>(non_ground_nodes);
        mna_matrix(in_idx, src_idx) = 1.0;
        mna_matrix(src_idx, in_idx) = 1.0;

        // Validate matrix invertibility during initial build(); on real-time pot updates
        // (out_error == nullptr), check PartialPivLU diagonal pivots in-place with zero heap allocations.
        if (out_error != nullptr) {
            const auto sz = static_cast<Eigen::Index>(system_size);
            lu = Eigen::PartialPivLU<Eigen::MatrixXd>(sz);
            rhs.setZero(sz);
            solution.setZero(sz);

            const Eigen::FullPivLU<Eigen::MatrixXd> check_lu(mna_matrix);
            if (!check_lu.isInvertible()) {
                ready = false;
                *out_error = "MNA matrix is singular (check circuit connectivity / short circuits).";
                return false;
            }
        }

        lu.compute(mna_matrix);
        const auto& lu_mat = lu.matrixLU();
        for (Eigen::Index i = 0; i < lu_mat.rows(); ++i) {
            const double diag = lu_mat(i, i);
            if (!std::isfinite(diag) || std::fabs(diag) < 1.0e-18) {
                ready = false;
                if (out_error != nullptr) {
                    *out_error = "MNA matrix is singular (zero pivot).";
                }
                return false;
            }
        }
        ready = true;
        return true;
    }
};

LinearMnaSolver::LinearMnaSolver()
    : impl_(std::make_unique<Impl>()) {}

LinearMnaSolver::~LinearMnaSolver() = default;
LinearMnaSolver::LinearMnaSolver(LinearMnaSolver&&) noexcept = default;
LinearMnaSolver& LinearMnaSolver::operator=(LinearMnaSolver&&) noexcept = default;

bool LinearMnaSolver::build(const CircuitNetlist& netlist, std::string& out_error) {
    out_error.clear();
    impl_->ready = false;
    impl_->resistors.clear();
    impl_->pots.clear();

    const std::size_t n = netlist.non_ground_node_count();
    if (n == 0) {
        out_error = "Netlist has no non-ground nodes.";
        return false;
    }
    if (netlist.input_node == kGroundNodeId || netlist.input_node > n) {
        out_error = "Invalid input_node in netlist.";
        return false;
    }
    if (netlist.output_node == kGroundNodeId || netlist.output_node > n) {
        out_error = "Invalid output_node in netlist.";
        return false;
    }

    for (const auto& comp : netlist.components) {
        switch (comp.type) {
        case ComponentType::Resistor: {
            const auto a = comp.pin_node("a");
            const auto b = comp.pin_node("b");
            if (!a || !b || !(comp.value > 0.0)) {
                out_error = "Invalid resistor component '" + comp.id + "'.";
                return false;
            }
            impl_->resistors.push_back(ResistorBranch{
                .node_a = *a,
                .node_b = *b,
                .conductance = 1.0 / comp.value,
            });
            break;
        }
        case ComponentType::Potentiometer: {
            const auto cw = comp.pin_node("cw");
            const auto wiper = comp.pin_node("wiper");
            const auto ccw = comp.pin_node("ccw");
            if (!cw || !wiper || !ccw || !(comp.value > 0.0)) {
                out_error = "Invalid potentiometer component '" + comp.id + "'.";
                return false;
            }
            impl_->pots.push_back(PotBranch{
                .node_cw = *cw,
                .node_wiper = *wiper,
                .node_ccw = *ccw,
                .total_resistance = comp.value,
                .taper = comp.pot.taper,
                .position = comp.pot.position,
            });
            break;
        }
        case ComponentType::Capacitor:
        case ComponentType::Diode:
        case ComponentType::OpAmp:
        case ComponentType::Bjt:
        case ComponentType::Jfet:
        case ComponentType::Triode:
            out_error = "LinearMnaSolver (Step 3.2) only supports resistive elements (R, Pot); "
                        "unsupported component '" + comp.id + "'.";
            return false;
        }
    }

    impl_->non_ground_nodes = n;
    impl_->system_size = n + 1; // N non-ground node voltages + 1 input voltage source branch current
    impl_->input_node = netlist.input_node;
    impl_->output_node = netlist.output_node;
    const auto sz = static_cast<Eigen::Index>(impl_->system_size);
    impl_->mna_matrix.setZero(sz, sz);

    return impl_->assemble_and_factorize(&out_error);
}

bool LinearMnaSolver::set_pot_position(std::size_t pot_index, double position) {
    if (!impl_->ready || pot_index >= impl_->pots.size()) {
        return false;
    }
    impl_->pots[pot_index].position = std::clamp(position, 0.0, 1.0);
    return impl_->assemble_and_factorize(nullptr);
}

double LinearMnaSolver::solve_output(double input_voltage) noexcept {
    if (!impl_->ready || !std::isfinite(input_voltage)) {
        return 0.0;
    }

    impl_->rhs.setZero();
    impl_->rhs(static_cast<Eigen::Index>(impl_->non_ground_nodes)) = input_voltage;

    // In-place solve using pre-allocated solution vector (zero heap allocation).
    impl_->solution.noalias() = impl_->lu.solve(impl_->rhs);

    const double v_out = impl_->solution(static_cast<Eigen::Index>(impl_->output_node - 1));
    return std::isfinite(v_out) ? v_out : 0.0;
}

double LinearMnaSolver::node_voltage(NodeId node_id) const noexcept {
    if (node_id == kGroundNodeId) {
        return 0.0;
    }
    if (!impl_->ready || node_id > impl_->non_ground_nodes) {
        return 0.0;
    }
    return impl_->solution(static_cast<Eigen::Index>(node_id - 1));
}

double LinearMnaSolver::input_source_current() const noexcept {
    if (!impl_->ready) {
        return 0.0;
    }
    return impl_->solution(static_cast<Eigen::Index>(impl_->non_ground_nodes));
}

bool LinearMnaSolver::is_ready() const noexcept {
    return impl_->ready;
}

std::size_t LinearMnaSolver::matrix_size() const noexcept {
    return impl_->system_size;
}

std::size_t LinearMnaSolver::potentiometer_count() const noexcept {
    return impl_->pots.size();
}

} // namespace tonegrid::dsp::spice
