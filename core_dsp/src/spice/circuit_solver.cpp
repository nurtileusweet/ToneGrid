#include "tonegrid/dsp/spice/circuit_solver.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include <Eigen/Dense>

namespace tonegrid::dsp::spice {

namespace {

constexpr double kGmin = 1.0e-12;
constexpr double kMinPotResistance = 1.0e-3;
constexpr double kThermalVoltage = 0.02585; // Vt at ~300K (Volts)
constexpr int kMaxNewtonIterations = 32;
constexpr double kNewtonVoltageTol = 5.0e-6;
constexpr double kMaxDiodeExpArg = 28.0;
constexpr double kOpAmpOutputConductance = 1.0 / 50.0; // 50 Ohm output impedance
constexpr double kOpAmpInputLeak = 1.0e-9;             // 1 GOhm input bias leak

struct ResistorBranch {
    NodeId node_a = kGroundNodeId;
    NodeId node_b = kGroundNodeId;
    double conductance = 0.0;
};

struct CapacitorBranch {
    NodeId node_a = kGroundNodeId;
    NodeId node_b = kGroundNodeId;
    double capacitance = 0.0;
    double g_eq = 0.0;    // 2*fs*C (Trapezoidal, linear) or 1.5*fs*C (BDF2, nonlinear)
    double v_prev = 0.0;  // v_a[n-1] - v_b[n-1]
    double v_prev2 = 0.0; // v_a[n-2] - v_b[n-2] (for L-stable BDF2)
    double i_prev = 0.0;  // i_c[n-1] (for Trapezoidal)
};

struct PotBranch {
    NodeId node_cw = kGroundNodeId;
    NodeId node_wiper = kGroundNodeId;
    NodeId node_ccw = kGroundNodeId;
    double total_resistance = 10000.0;
    PotTaper taper = PotTaper::Linear;
    double position = 0.5;
};

struct DiodeBranch {
    NodeId anode = kGroundNodeId;
    NodeId cathode = kGroundNodeId;
    double is = 2.52e-9;
    double v_te = 1.752 * kThermalVoltage;
    double v_crit = 0.6;
    double v_prev = 0.0;
};

struct OpAmpBranch {
    NodeId in_pos = kGroundNodeId;
    NodeId in_neg = kGroundNodeId;
    NodeId out = kGroundNodeId;
    double open_loop_gain = 1.0e5;
    double rail_voltage = 3.5;
    double output_conductance = kOpAmpOutputConductance;
    double input_conductance = kOpAmpInputLeak;
    double vd_prev = 0.0;
};

struct BjtBranch {
    NodeId c = kGroundNodeId;
    NodeId b = kGroundNodeId;
    NodeId e = kGroundNodeId;
    double polarity_sign = 1.0; // +1 for NPN, -1 for PNP
    double alpha_f = 200.0 / 201.0;
    double alpha_r = 2.0 / 3.0;
    double is = 1.0e-14;
    double v_te = kThermalVoltage;
    double v_crit = 0.7;
    double vbe_prev = 0.0;
    double vbc_prev = 0.0;
};

struct JfetBranch {
    NodeId d = kGroundNodeId;
    NodeId g = kGroundNodeId;
    NodeId s = kGroundNodeId;
    double vp = -1.2;
    double beta = 0.0012 / (1.2 * 1.2);
    double lambda = 0.02;
    double vgs_prev = 0.0;
    double vds_prev = 0.0;
};

struct TriodeBranch {
    NodeId p = kGroundNodeId; // Plate (Anode)
    NodeId g = kGroundNodeId; // Control Grid
    NodeId k = kGroundNodeId; // Cathode
    double mu = 100.0;
    double ex = 1.4;
    double kg1 = 1060.0;
    double kp = 600.0;
    double kvb = 300.0;
    double vct = 0.5;
    double vgk_prev = 0.0;
    double vpk_prev = 0.0;
};

[[nodiscard]] double effective_pot_ratio(double position, PotTaper taper) noexcept {
    const double p = std::clamp(position, 0.0, 1.0);
    if (taper == PotTaper::Logarithmic) {
        return (std::pow(10.0, p) - 1.0) / 9.0;
    }
    return p;
}

void stamp_matrix_entry(Eigen::MatrixXd& matrix, NodeId row, NodeId col, double value) noexcept {
    if (row == kGroundNodeId || col == kGroundNodeId || !std::isfinite(value)) {
        return;
    }
    matrix(static_cast<Eigen::Index>(row - 1), static_cast<Eigen::Index>(col - 1)) += value;
}

void stamp_conductance(Eigen::MatrixXd& matrix, NodeId a, NodeId b, double g) noexcept {
    if (a == b || !(g > 0.0) || !std::isfinite(g)) {
        return;
    }
    stamp_matrix_entry(matrix, a, a, g);
    stamp_matrix_entry(matrix, b, b, g);
    stamp_matrix_entry(matrix, a, b, -g);
    stamp_matrix_entry(matrix, b, a, -g);
}

void stamp_vccs(
    Eigen::MatrixXd& matrix,
    NodeId out_pos,
    NodeId out_neg,
    NodeId ctrl_pos,
    NodeId ctrl_neg,
    double gm) noexcept {
    // Current gm * (v_ctrl_pos - v_ctrl_neg) flowing from out_pos -> out_neg.
    stamp_matrix_entry(matrix, out_pos, ctrl_pos, gm);
    stamp_matrix_entry(matrix, out_pos, ctrl_neg, -gm);
    stamp_matrix_entry(matrix, out_neg, ctrl_pos, -gm);
    stamp_matrix_entry(matrix, out_neg, ctrl_neg, gm);
}

void stamp_current_source(Eigen::VectorXd& rhs, NodeId from_node, NodeId to_node, double current) noexcept {
    if (from_node == to_node || !std::isfinite(current)) {
        return;
    }
    if (from_node != kGroundNodeId) {
        rhs(static_cast<Eigen::Index>(from_node - 1)) -= current;
    }
    if (to_node != kGroundNodeId) {
        rhs(static_cast<Eigen::Index>(to_node - 1)) += current;
    }
}

void evaluate_pn_junction(
    double is,
    double v_te,
    double v_j,
    double& out_i,
    double& out_g) noexcept {
    const double v_max = v_te * kMaxDiodeExpArg;
    if (v_j <= v_max) {
        const double arg = std::max(-80.0, v_j / v_te);
        const double exp_v = std::exp(arg);
        out_i = is * (exp_v - 1.0) + kGmin * v_j;
        out_g = (is / v_te) * exp_v + kGmin;
    } else {
        const double exp_max = std::exp(kMaxDiodeExpArg);
        const double id_max = is * (exp_max - 1.0) + kGmin * v_max;
        out_g = (is / v_te) * exp_max + kGmin;
        out_i = id_max + out_g * (v_j - v_max);
    }
}

[[nodiscard]] double limit_pn_voltage(
    double v_new,
    double v_old,
    double v_te,
    double v_crit,
    bool& was_limited) noexcept {
    was_limited = false;
    if (!std::isfinite(v_new)) {
        was_limited = true;
        return v_old;
    }
    if (v_new > v_crit && std::fabs(v_new - v_old) > 2.0 * v_te) {
        was_limited = true;
        if (v_old > 0.0) {
            const double arg = 1.0 + (v_new - v_old) / v_te;
            if (arg > 0.0) {
                v_new = v_old + v_te * std::log(arg);
            } else {
                v_new = v_crit;
            }
        } else {
            v_new = v_te * std::log(std::max(1.0, v_new / v_te));
        }
    }
    const double clamped = std::clamp(v_new, -50.0, 50.0);
    if (clamped != v_new) {
        was_limited = true;
    }
    return clamped;
}

// Smooth C1 softplus(x) = eps * log(1 + exp(x / eps)) and its derivative sigmoid(x / eps).
void softplus_eval(double x, double eps, double& out_val, double& out_deriv) noexcept {
    const double z = x / eps;
    if (z > 30.0) {
        out_val = x;
        out_deriv = 1.0;
    } else if (z < -30.0) {
        out_val = 0.0;
        out_deriv = 0.0;
    } else {
        const double ez = std::exp(z);
        out_val = eps * std::log1p(ez);
        out_deriv = ez / (1.0 + ez);
    }
}

void evaluate_jfet_drain_current(
    const JfetBranch& q,
    double vgs,
    double vds,
    double& out_id,
    double& out_gm,
    double& out_gds) noexcept {
    constexpr double kEps = 0.025; // Smooth pinch-off knee (25 mV)

    // Handle inverted Vds (< 0) symmetrically by swapping effective D/S roles.
    const bool inverted = (vds < 0.0);
    const double eff_vds = inverted ? -vds : vds;
    const double eff_vgs = inverted ? (vgs - vds) : vgs; // vgd when inverted

    double v_ov = 0.0;
    double dv_ov_dvgs = 0.0;
    softplus_eval(eff_vgs - q.vp, kEps, v_ov, dv_ov_dvgs);

    const double mod = 1.0 + q.lambda * eff_vds;
    double id_mag = 0.0;
    double d_id_dvov = 0.0;
    double d_id_dvds = 0.0;

    if (eff_vds < v_ov) {
        // Triode (ohmic) region: Id = beta * (2 * v_ov * vds - vds^2) * (1 + lambda * vds)
        const double poly = 2.0 * v_ov * eff_vds - eff_vds * eff_vds;
        id_mag = q.beta * poly * mod;
        d_id_dvov = q.beta * (2.0 * eff_vds) * mod;
        d_id_dvds = q.beta * ((2.0 * v_ov - 2.0 * eff_vds) * mod + poly * q.lambda);
    } else {
        // Saturation region: Id = beta * v_ov^2 * (1 + lambda * vds)
        const double ov2 = v_ov * v_ov;
        id_mag = q.beta * ov2 * mod;
        d_id_dvov = q.beta * (2.0 * v_ov) * mod;
        d_id_dvds = q.beta * ov2 * q.lambda;
    }

    const double eff_gm = d_id_dvov * dv_ov_dvgs;
    const double eff_gds = std::max(kGmin, d_id_dvds);

    if (!inverted) {
        out_id = id_mag + kGmin * vds;
        out_gm = eff_gm;
        out_gds = eff_gds;
    } else {
        // i_d = -id_mag(vgs - vds, -vds)
        // di_d/dvgs = -eff_gm
        // di_d/dvds = -eff_gm * (-1) - eff_gds * (-1) = eff_gm + eff_gds
        out_id = -id_mag + kGmin * vds;
        out_gm = -eff_gm;
        out_gds = std::max(kGmin, eff_gm + eff_gds);
    }
}

// Smooth C1 Norman Koren Vacuum Tube Triode plate current model + exact Jacobian (gm, gpk).
// Valid across both low-voltage starved-plate pedals (9V-24V) and classic tube amps (150V-400V).
void evaluate_triode_plate_current(
    const TriodeBranch& t,
    double vgk,
    double vpk,
    double& out_ip,
    double& out_gm,
    double& out_gpk) noexcept {
    const double s2 = t.kvb + vpk * vpk;
    const double s = std::sqrt(std::max(1.0e-6, s2));
    const double vg_eff = vgk + t.vct;
    const double u = (1.0 / std::max(1.0, t.mu)) + (vg_eff / s);
    const double du_dvgk = 1.0 / s;
    const double du_dvpk = -(vg_eff * vpk) / (s * s2);

    const double x = t.kp * u;
    double sp_x = 0.0;
    double sig_x = 0.0;
    softplus_eval(x, 1.0, sp_x, sig_x);

    const double e1 = (vpk / t.kp) * sp_x;
    const double de1_dvgk = vpk * sig_x * du_dvgk;
    const double de1_dvpk = (sp_x / t.kp) + vpk * sig_x * du_dvpk;

    constexpr double kE1Knee = 0.20;
    double e_pos = 0.0;
    double de_pos_de1 = 0.0;
    softplus_eval(e1, kE1Knee, e_pos, de_pos_de1);
    const double e_safe = std::max(1.0e-9, e_pos);

    const double scale = 2.0 / std::max(1.0, t.kg1);
    const double ip_raw = scale * std::pow(e_safe, t.ex);
    const double dip_de1 = scale * t.ex * std::pow(e_safe, t.ex - 1.0) * de_pos_de1;

    // Smooth forward plate conduction gate w(vpk) = sigmoid(vpk / 2.0)
    const double z_w = std::clamp(vpk * 0.5, -30.0, 30.0);
    const double ew = std::exp(-z_w);
    const double w = 1.0 / (1.0 + ew);
    const double dw_dvpk = 0.5 * w * (1.0 - w);

    out_ip = w * ip_raw + kGmin * vpk;
    out_gm = std::max(0.0, w * dip_de1 * de1_dvgk);
    out_gpk = std::max(kGmin, dw_dvpk * ip_raw + w * dip_de1 * de1_dvpk + kGmin);
}

std::optional<NodeId> find_supply_rail_node(const CircuitNetlist& netlist) noexcept {
    if (const auto n = netlist.find_node("vcc")) return n;
    if (const auto n = netlist.find_node("VCC")) return n;
    if (const auto n = netlist.find_node("V+")) return n;
    if (const auto n = netlist.find_node("v+")) return n;
    return std::nullopt;
}

} // namespace

struct CircuitSolver::Impl {
    bool ready = false;
    double sample_rate = 48000.0;
    double supply_voltage = 9.0;
    std::size_t non_ground_nodes = 0;
    std::size_t voltage_source_count = 1; // 1 for Vin, +1 if Vcc rail exists
    std::size_t system_size = 0;

    NodeId input_node = kGroundNodeId;
    NodeId output_node = kGroundNodeId;
    std::optional<NodeId> vcc_node;

    std::vector<ResistorBranch> resistors;
    std::vector<CapacitorBranch> capacitors;
    std::vector<PotBranch> pots;
    std::vector<DiodeBranch> diodes;
    std::vector<OpAmpBranch> opamps;
    std::vector<BjtBranch> bjts;
    std::vector<JfetBranch> jfets;
    std::vector<TriodeBranch> triodes;

    // Pre-allocated Eigen workspace (zero allocations in process_sample).
    Eigen::MatrixXd base_matrix;
    Eigen::MatrixXd linear_matrix;
    Eigen::MatrixXd jacobian_matrix;
    Eigen::PartialPivLU<Eigen::MatrixXd> linear_lu;
    Eigen::PartialPivLU<Eigen::MatrixXd> nr_lu;
    Eigen::VectorXd base_rhs;
    Eigen::VectorXd nr_rhs;
    Eigen::VectorXd solution;
    Eigen::VectorXd prev_solution;

    // Saved DC bias solution for reset_state().
    Eigen::VectorXd dc_solution;
    std::vector<double> dc_cap_voltages;

    // Exact Schur-complement reduction workspace for fast nonlinear Newton-Raphson.
    // Eliminates purely linear nodes + voltage-source branches once per pot change,
    // shrinking the per-iteration LU from system_size^3 to nl_count^3 (5x-10x faster).
    bool use_schur = false;
    std::vector<int> nl_indices;
    std::vector<int> lin_indices;
    std::vector<int> full_to_nl; // size system_size, -1 if linear
    Eigen::MatrixXd schur_A_LL;
    Eigen::MatrixXd schur_A_LN;
    Eigen::MatrixXd schur_A_NL;
    Eigen::MatrixXd schur_K;     // A_LL^-1 * A_LN
    Eigen::MatrixXd schur_S_NN;  // A_NN - A_NL * K
    Eigen::MatrixXd schur_jac;   // nl_count x nl_count
    Eigen::PartialPivLU<Eigen::MatrixXd> schur_lu_LL;
    Eigen::PartialPivLU<Eigen::MatrixXd> schur_nr_lu;
    Eigen::VectorXd schur_b_L;
    Eigen::VectorXd schur_b_N;
    Eigen::VectorXd schur_y_L;
    Eigen::VectorXd schur_rhs_N;
    Eigen::VectorXd schur_x_N;
    Eigen::VectorXd schur_prev_x_N;
    Eigen::VectorXd schur_x_L;

    [[nodiscard]] bool is_nonlinear() const noexcept {
        return !diodes.empty() || !opamps.empty() || !bjts.empty() || !jfets.empty() || !triodes.empty();
    }

    void stamp_static_linear(Eigen::MatrixXd& mat, bool include_capacitors) {
        const auto sz = static_cast<Eigen::Index>(system_size);
        mat.setZero(sz, sz);

        for (std::size_t i = 0; i < non_ground_nodes; ++i) {
            const auto idx = static_cast<Eigen::Index>(i);
            mat(idx, idx) += kGmin;
        }

        for (const auto& r : resistors) {
            stamp_conductance(mat, r.node_a, r.node_b, r.conductance);
        }

        if (include_capacitors) {
            const bool use_bdf2 = is_nonlinear();
            for (auto& c : capacitors) {
                c.g_eq = (use_bdf2 ? 1.5 : 2.0) * sample_rate * c.capacitance;
                stamp_conductance(mat, c.node_a, c.node_b, c.g_eq);
            }
        }

        // Input bias / termination conductance on OpAmp & LM386 inputs (50 kOhm for LM386, ~1 GOhm for op-amps).
        for (const auto& oa : opamps) {
            stamp_conductance(mat, oa.in_pos, kGroundNodeId, oa.input_conductance);
            stamp_conductance(mat, oa.in_neg, kGroundNodeId, oa.input_conductance);
        }

        // Ideal input voltage source at branch index `non_ground_nodes`
        const auto in_idx = static_cast<Eigen::Index>(input_node - 1);
        const auto vin_src_idx = static_cast<Eigen::Index>(non_ground_nodes);
        mat(in_idx, vin_src_idx) = 1.0;
        mat(vin_src_idx, in_idx) = 1.0;

        // Optional ideal DC supply rail source at branch index `non_ground_nodes + 1`
        if (vcc_node.has_value()) {
            const auto vcc_idx = static_cast<Eigen::Index>(*vcc_node - 1);
            const auto vcc_src_idx = static_cast<Eigen::Index>(non_ground_nodes + 1);
            mat(vcc_idx, vcc_src_idx) = 1.0;
            mat(vcc_src_idx, vcc_idx) = 1.0;
        }
    }

    void stamp_pots(Eigen::MatrixXd& mat) const noexcept {
        for (const auto& pot : pots) {
            const double ratio = effective_pot_ratio(pot.position, pot.taper);
            const double r_bottom = std::max(kMinPotResistance, pot.total_resistance * ratio);
            const double r_top = std::max(kMinPotResistance, pot.total_resistance * (1.0 - ratio));
            stamp_conductance(mat, pot.node_cw, pot.node_wiper, 1.0 / r_top);
            stamp_conductance(mat, pot.node_wiper, pot.node_ccw, 1.0 / r_bottom);
        }
    }

    void init_schur_partition() {
        use_schur = false;
        nl_indices.clear();
        lin_indices.clear();
        full_to_nl.assign(system_size, -1);

        if (!is_nonlinear() || system_size == 0) {
            return;
        }

        std::vector<bool> is_nl(system_size, false);
        auto mark_node = [&](NodeId id) {
            if (id != kGroundNodeId && id <= non_ground_nodes) {
                is_nl[id - 1] = true;
            }
        };

        for (const auto& d : diodes) {
            mark_node(d.anode);
            mark_node(d.cathode);
        }
        for (const auto& oa : opamps) {
            mark_node(oa.in_pos);
            mark_node(oa.in_neg);
            mark_node(oa.out);
        }
        for (const auto& q : bjts) {
            mark_node(q.c);
            mark_node(q.b);
            mark_node(q.e);
        }
        for (const auto& q : jfets) {
            mark_node(q.d);
            mark_node(q.g);
            mark_node(q.s);
        }
        for (const auto& t : triodes) {
            mark_node(t.p);
            mark_node(t.g);
            mark_node(t.k);
        }

        // If a voltage source touches a nonlinear node, include its branch current in N
        // so that A_LL remains strictly nonsingular.
        if (input_node != kGroundNodeId && is_nl[input_node - 1]) {
            is_nl[non_ground_nodes] = true;
        }
        if (vcc_node.has_value() && *vcc_node != kGroundNodeId && is_nl[*vcc_node - 1]) {
            is_nl[non_ground_nodes + 1] = true;
        }

        for (std::size_t i = 0; i < system_size; ++i) {
            if (is_nl[i]) {
                full_to_nl[i] = static_cast<int>(nl_indices.size());
                nl_indices.push_back(static_cast<int>(i));
            } else {
                lin_indices.push_back(static_cast<int>(i));
            }
        }

        // Only enable Schur reduction when there are linear nodes to eliminate.
        if (lin_indices.size() < 2 || nl_indices.empty()) {
            return;
        }

        const auto nL = static_cast<Eigen::Index>(lin_indices.size());
        const auto nN = static_cast<Eigen::Index>(nl_indices.size());
        schur_A_LL.setZero(nL, nL);
        schur_A_LN.setZero(nL, nN);
        schur_A_NL.setZero(nN, nL);
        schur_K.setZero(nL, nN);
        schur_S_NN.setZero(nN, nN);
        schur_jac.setZero(nN, nN);
        schur_b_L.setZero(nL);
        schur_b_N.setZero(nN);
        schur_y_L.setZero(nL);
        schur_rhs_N.setZero(nN);
        schur_x_N.setZero(nN);
        schur_prev_x_N.setZero(nN);
        schur_x_L.setZero(nL);
        use_schur = true;
    }

    void update_schur_complement() noexcept {
        if (!use_schur) {
            return;
        }
        const auto nL = static_cast<Eigen::Index>(lin_indices.size());
        const auto nN = static_cast<Eigen::Index>(nl_indices.size());

        for (Eigen::Index r = 0; r < nL; ++r) {
            const int fr = lin_indices[static_cast<std::size_t>(r)];
            for (Eigen::Index c = 0; c < nL; ++c) {
                schur_A_LL(r, c) = linear_matrix(fr, lin_indices[static_cast<std::size_t>(c)]);
            }
            for (Eigen::Index c = 0; c < nN; ++c) {
                schur_A_LN(r, c) = linear_matrix(fr, nl_indices[static_cast<std::size_t>(c)]);
            }
        }
        for (Eigen::Index r = 0; r < nN; ++r) {
            const int fr = nl_indices[static_cast<std::size_t>(r)];
            for (Eigen::Index c = 0; c < nL; ++c) {
                schur_A_NL(r, c) = linear_matrix(fr, lin_indices[static_cast<std::size_t>(c)]);
            }
            for (Eigen::Index c = 0; c < nN; ++c) {
                schur_S_NN(r, c) = linear_matrix(fr, nl_indices[static_cast<std::size_t>(c)]);
            }
        }

        schur_lu_LL.compute(schur_A_LL);
        schur_K.noalias() = schur_lu_LL.solve(schur_A_LN);
        if (!schur_K.allFinite()) {
            use_schur = false;
            return;
        }
        schur_S_NN.noalias() -= schur_A_NL * schur_K;
        if (!schur_S_NN.allFinite()) {
            use_schur = false;
        }
    }

    void update_pots_and_factorize_rt() noexcept {
        linear_matrix = base_matrix;
        stamp_pots(linear_matrix);
        if (!is_nonlinear()) {
            linear_lu.compute(linear_matrix);
        } else if (use_schur) {
            update_schur_complement();
        }
    }

    [[nodiscard]] double voltage_at(const Eigen::VectorXd& vec, NodeId node) const noexcept {
        if (node == kGroundNodeId || node > non_ground_nodes) {
            return 0.0;
        }
        return vec(static_cast<Eigen::Index>(node - 1));
    }

    void stamp_nonlinear_devices(Eigen::MatrixXd& jac, Eigen::VectorXd& rhs) const noexcept {
        // 1. Diodes (Shockley companion model)
        for (const auto& d : diodes) {
            double id = 0.0;
            double gd = 0.0;
            evaluate_pn_junction(d.is, d.v_te, d.v_prev, id, gd);
            const double i_eq = id - gd * d.v_prev;
            stamp_conductance(jac, d.anode, d.cathode, gd);
            stamp_current_source(rhs, d.anode, d.cathode, i_eq);
        }

        // 2. OpAmps & LM386 Power Amp (smooth tanh rail-saturating VCVS with realistic Z_out)
        for (const auto& oa : opamps) {
            const double scale = oa.open_loop_gain / oa.rail_voltage;
            const double arg = std::clamp(scale * oa.vd_prev, -40.0, 40.0);
            const double th = std::tanh(arg);
            // Keep a tiny non-zero floor on sech^2 so the Jacobian never flattens completely in rail saturation.
            const double sech2 = std::max(1.0 - th * th, 1.0e-6);
            const double v_target = oa.rail_voltage * th;
            const double dv_dvd = oa.open_loop_gain * sech2;

            const double g_out = oa.output_conductance;
            const double gm = g_out * dv_dvd;

            // i_out = g_out * v_out - gm * (v_pos - v_neg) + (gm * vd_prev - g_out * v_target)
            stamp_matrix_entry(jac, oa.out, oa.out, g_out);
            stamp_matrix_entry(jac, oa.out, oa.in_pos, -gm);
            stamp_matrix_entry(jac, oa.out, oa.in_neg, gm);
            if (oa.out != kGroundNodeId) {
                rhs(static_cast<Eigen::Index>(oa.out - 1)) += g_out * v_target - gm * oa.vd_prev;
            }
        }

        // 3. BJTs (Ebers-Moll NPN/PNP)
        for (const auto& q : bjts) {
            double i_f = 0.0, g_f = 0.0;
            double i_r = 0.0, g_r = 0.0;
            evaluate_pn_junction(q.is, q.v_te, q.vbe_prev, i_f, g_f);
            evaluate_pn_junction(q.is, q.v_te, q.vbc_prev, i_r, g_r);

            const double s = q.polarity_sign;
            // Branch currents leaving terminals (for NPN s=+1):
            //   i_c = s * (alpha_f * i_f - i_r)
            //   i_e = s * (-i_f + alpha_r * i_r)
            //   i_b = s * ((1 - alpha_f) * i_f + (1 - alpha_r) * i_r)
            const double i_f_eq = i_f - g_f * q.vbe_prev;
            const double i_r_eq = i_r - g_r * q.vbc_prev;

            // Forward junction (BE): di_f/dv_be = g_f, v_be = s*(v_b - v_e)
            // Contributes: +g_f*(v_b - v_e) to E(-), +alpha_f*g_f*(v_b - v_e) to C(+), +(1-alpha_f)*g_f*(v_b - v_e) to B(+)
            stamp_vccs(jac, q.b, q.e, q.b, q.e, (1.0 - q.alpha_f) * g_f);
            stamp_vccs(jac, q.c, q.e, q.b, q.e, q.alpha_f * g_f);
            stamp_current_source(rhs, q.b, q.e, s * (1.0 - q.alpha_f) * i_f_eq);
            stamp_current_source(rhs, q.c, q.e, s * q.alpha_f * i_f_eq);

            // Reverse junction (BC): di_r/dv_bc = g_r, v_bc = s*(v_b - v_c)
            stamp_vccs(jac, q.b, q.c, q.b, q.c, (1.0 - q.alpha_r) * g_r);
            stamp_vccs(jac, q.e, q.c, q.b, q.c, q.alpha_r * g_r);
            stamp_current_source(rhs, q.b, q.c, s * (1.0 - q.alpha_r) * i_r_eq);
            stamp_current_source(rhs, q.e, q.c, s * q.alpha_r * i_r_eq);
        }

        // 4. JFETs (N-channel Shichman-Hodges + gate-source protection junction)
        for (const auto& q : jfets) {
            double id = 0.0, gm = 0.0, gds = 0.0;
            evaluate_jfet_drain_current(q, q.vgs_prev, q.vds_prev, id, gm, gds);
            const double id_eq = id - gm * q.vgs_prev - gds * q.vds_prev;

            stamp_conductance(jac, q.d, q.s, gds);
            stamp_vccs(jac, q.d, q.s, q.g, q.s, gm);
            stamp_current_source(rhs, q.d, q.s, id_eq);

            // Gate-source PN diode (prevents forward-biased gate from floating)
            double igs = 0.0, ggs = 0.0;
            evaluate_pn_junction(1.0e-14, kThermalVoltage, q.vgs_prev, igs, ggs);
            const double igs_eq = igs - ggs * q.vgs_prev;
            stamp_conductance(jac, q.g, q.s, ggs);
            stamp_current_source(rhs, q.g, q.s, igs_eq);
        }

        // 5. Vacuum Tube Triodes (Norman Koren + warm grid-cathode conduction compression)
        for (const auto& t : triodes) {
            double ip = 0.0, gm = 0.0, gpk = 0.0;
            evaluate_triode_plate_current(t, t.vgk_prev, t.vpk_prev, ip, gm, gpk);
            const double ip_eq = ip - gm * t.vgk_prev - gpk * t.vpk_prev;

            stamp_conductance(jac, t.p, t.k, gpk);
            stamp_vccs(jac, t.p, t.k, t.g, t.k, gm);
            stamp_current_source(rhs, t.p, t.k, ip_eq);

            // Soft grid-cathode conduction when grid goes positive (authentic tube blocking compression)
            double igk = 0.0, ggk = 0.0;
            evaluate_pn_junction(1.0e-9, 0.08, t.vgk_prev, igk, ggk);
            const double igk_eq = igk - ggk * t.vgk_prev;
            stamp_conductance(jac, t.g, t.k, ggk);
            stamp_current_source(rhs, t.g, t.k, igk_eq);
        }
    }

    [[nodiscard]] int nl_slot(NodeId id) const noexcept {
        if (id == kGroundNodeId || id > non_ground_nodes) {
            return -1;
        }
        return full_to_nl[id - 1];
    }

    [[nodiscard]] double voltage_at_nl(const Eigen::VectorXd& vec_N, NodeId id) const noexcept {
        const int s = nl_slot(id);
        return (s >= 0) ? vec_N(s) : 0.0;
    }

    void stamp_nonlinear_devices_reduced(Eigen::MatrixXd& jac, Eigen::VectorXd& rhs) const noexcept {
        auto add_m = [&](NodeId r, NodeId c, double val) {
            const int sr = nl_slot(r);
            const int sc = nl_slot(c);
            if (sr >= 0 && sc >= 0 && std::isfinite(val)) {
                jac(sr, sc) += val;
            }
        };
        auto add_g = [&](NodeId a, NodeId b, double g) {
            if (a == b || !(g > 0.0) || !std::isfinite(g)) return;
            add_m(a, a, g);
            add_m(b, b, g);
            add_m(a, b, -g);
            add_m(b, a, -g);
        };
        auto add_vccs = [&](NodeId op, NodeId on, NodeId cp, NodeId cn, double gm) {
            add_m(op, cp, gm);
            add_m(op, cn, -gm);
            add_m(on, cp, -gm);
            add_m(on, cn, gm);
        };
        auto add_i = [&](NodeId from_n, NodeId to_n, double cur) {
            if (from_n == to_n || !std::isfinite(cur)) return;
            const int sf = nl_slot(from_n);
            const int st = nl_slot(to_n);
            if (sf >= 0) rhs(sf) -= cur;
            if (st >= 0) rhs(st) += cur;
        };

        for (const auto& d : diodes) {
            double id = 0.0, gd = 0.0;
            evaluate_pn_junction(d.is, d.v_te, d.v_prev, id, gd);
            const double i_eq = id - gd * d.v_prev;
            add_g(d.anode, d.cathode, gd);
            add_i(d.anode, d.cathode, i_eq);
        }

        for (const auto& oa : opamps) {
            const double scale = oa.open_loop_gain / oa.rail_voltage;
            const double arg = std::clamp(scale * oa.vd_prev, -40.0, 40.0);
            const double th = std::tanh(arg);
            const double sech2 = std::max(1.0 - th * th, 1.0e-6);
            const double v_target = oa.rail_voltage * th;
            const double dv_dvd = oa.open_loop_gain * sech2;

            const double g_out = oa.output_conductance;
            const double gm = g_out * dv_dvd;

            add_m(oa.out, oa.out, g_out);
            add_m(oa.out, oa.in_pos, -gm);
            add_m(oa.out, oa.in_neg, gm);
            const int so = nl_slot(oa.out);
            if (so >= 0) {
                rhs(so) += g_out * v_target - gm * oa.vd_prev;
            }
        }

        for (const auto& q : bjts) {
            double i_f = 0.0, g_f = 0.0, i_r = 0.0, g_r = 0.0;
            evaluate_pn_junction(q.is, q.v_te, q.vbe_prev, i_f, g_f);
            evaluate_pn_junction(q.is, q.v_te, q.vbc_prev, i_r, g_r);
            const double s = q.polarity_sign;
            const double i_f_eq = i_f - g_f * q.vbe_prev;
            const double i_r_eq = i_r - g_r * q.vbc_prev;

            add_vccs(q.b, q.e, q.b, q.e, (1.0 - q.alpha_f) * g_f);
            add_vccs(q.c, q.e, q.b, q.e, q.alpha_f * g_f);
            add_i(q.b, q.e, s * (1.0 - q.alpha_f) * i_f_eq);
            add_i(q.c, q.e, s * q.alpha_f * i_f_eq);

            add_vccs(q.b, q.c, q.b, q.c, (1.0 - q.alpha_r) * g_r);
            add_vccs(q.e, q.c, q.b, q.c, q.alpha_r * g_r);
            add_i(q.b, q.c, s * (1.0 - q.alpha_r) * i_r_eq);
            add_i(q.e, q.c, s * q.alpha_r * i_r_eq);
        }

        for (const auto& q : jfets) {
            double id = 0.0, gm = 0.0, gds = 0.0;
            evaluate_jfet_drain_current(q, q.vgs_prev, q.vds_prev, id, gm, gds);
            const double id_eq = id - gm * q.vgs_prev - gds * q.vds_prev;
            add_g(q.d, q.s, gds);
            add_vccs(q.d, q.s, q.g, q.s, gm);
            add_i(q.d, q.s, id_eq);

            double igs = 0.0, ggs = 0.0;
            evaluate_pn_junction(1.0e-14, kThermalVoltage, q.vgs_prev, igs, ggs);
            const double igs_eq = igs - ggs * q.vgs_prev;
            add_g(q.g, q.s, ggs);
            add_i(q.g, q.s, igs_eq);
        }

        for (const auto& t : triodes) {
            double ip = 0.0, gm = 0.0, gpk = 0.0;
            evaluate_triode_plate_current(t, t.vgk_prev, t.vpk_prev, ip, gm, gpk);
            const double ip_eq = ip - gm * t.vgk_prev - gpk * t.vpk_prev;
            add_g(t.p, t.k, gpk);
            add_vccs(t.p, t.k, t.g, t.k, gm);
            add_i(t.p, t.k, ip_eq);

            double igk = 0.0, ggk = 0.0;
            evaluate_pn_junction(1.0e-9, 0.08, t.vgk_prev, igk, ggk);
            const double igk_eq = igk - ggk * t.vgk_prev;
            add_g(t.g, t.k, ggk);
            add_i(t.g, t.k, igk_eq);
        }
    }

    void solve_nonlinear_schur(const Eigen::VectorXd& rhs_in, int max_iters) noexcept {
        const auto nL = static_cast<Eigen::Index>(lin_indices.size());
        const auto nN = static_cast<Eigen::Index>(nl_indices.size());

        for (Eigen::Index r = 0; r < nL; ++r) {
            schur_b_L(r) = rhs_in(lin_indices[static_cast<std::size_t>(r)]);
        }
        for (Eigen::Index r = 0; r < nN; ++r) {
            const int fr = nl_indices[static_cast<std::size_t>(r)];
            schur_b_N(r) = rhs_in(fr);
            schur_x_N(r) = solution(fr);
        }

        // Exact elimination of all purely linear nodes (solved ONCE per sample, outside Newton!).
        schur_y_L.noalias() = schur_lu_LL.solve(schur_b_L);
        schur_b_N.noalias() -= schur_A_NL * schur_y_L;

        for (auto& d : diodes) {
            d.v_prev = std::clamp(
                voltage_at_nl(schur_x_N, d.anode) - voltage_at_nl(schur_x_N, d.cathode), -50.0, 50.0);
        }
        for (auto& oa : opamps) {
            oa.vd_prev = std::clamp(
                voltage_at_nl(schur_x_N, oa.in_pos) - voltage_at_nl(schur_x_N, oa.in_neg), -50.0, 50.0);
        }
        for (auto& q : bjts) {
            q.vbe_prev = std::clamp(
                q.polarity_sign * (voltage_at_nl(schur_x_N, q.b) - voltage_at_nl(schur_x_N, q.e)), -50.0, 50.0);
            q.vbc_prev = std::clamp(
                q.polarity_sign * (voltage_at_nl(schur_x_N, q.b) - voltage_at_nl(schur_x_N, q.c)), -50.0, 50.0);
        }
        for (auto& q : jfets) {
            q.vgs_prev = std::clamp(
                voltage_at_nl(schur_x_N, q.g) - voltage_at_nl(schur_x_N, q.s), -50.0, 50.0);
            q.vds_prev = std::clamp(
                voltage_at_nl(schur_x_N, q.d) - voltage_at_nl(schur_x_N, q.s), -50.0, 50.0);
        }
        for (auto& t : triodes) {
            t.vgk_prev = std::clamp(
                voltage_at_nl(schur_x_N, t.g) - voltage_at_nl(schur_x_N, t.k), -100.0, 50.0);
            t.vpk_prev = std::clamp(
                voltage_at_nl(schur_x_N, t.p) - voltage_at_nl(schur_x_N, t.k), -50.0, 600.0);
        }

        for (int iter = 0; iter < max_iters; ++iter) {
            schur_jac = schur_S_NN;
            schur_rhs_N = schur_b_N;
            stamp_nonlinear_devices_reduced(schur_jac, schur_rhs_N);

            schur_nr_lu.compute(schur_jac);
            schur_prev_x_N = schur_x_N;
            schur_x_N.noalias() = schur_nr_lu.solve(schur_rhs_N);

            if (!schur_x_N.allFinite()) {
                schur_x_N = schur_prev_x_N;
                break;
            }

            bool any_limited = false;
            double max_dev_delta = 0.0;

            for (auto& d : diodes) {
                const double vd_raw = voltage_at_nl(schur_x_N, d.anode) - voltage_at_nl(schur_x_N, d.cathode);
                bool lim = false;
                const double vd_lim = limit_pn_voltage(vd_raw, d.v_prev, d.v_te, d.v_crit, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vd_lim - d.v_prev));
                d.v_prev = vd_lim;
            }

            for (auto& oa : opamps) {
                const double vd_raw = std::clamp(
                    voltage_at_nl(schur_x_N, oa.in_pos) - voltage_at_nl(schur_x_N, oa.in_neg), -50.0, 50.0);
                const double v_lin = std::max(1.0e-5, oa.rail_voltage / std::max(1.0, oa.open_loop_gain));
                double vd_next = vd_raw;
                const double diff = vd_raw - oa.vd_prev;
                if (oa.vd_prev * vd_raw < 0.0 && std::fabs(diff) > 4.0 * v_lin) {
                    vd_next = std::copysign(0.5 * v_lin, vd_raw);
                    any_limited = true;
                } else if (std::fabs(vd_raw) < std::fabs(oa.vd_prev) &&
                           std::fabs(oa.vd_prev) > 4.0 * v_lin &&
                           std::fabs(vd_raw) > 2.0 * v_lin) {
                    const double max_step = std::max(4.0 * v_lin, 0.75 * std::fabs(oa.vd_prev));
                    if (std::fabs(diff) > max_step) {
                        vd_next = oa.vd_prev + std::copysign(max_step, diff);
                        any_limited = true;
                    }
                }
                max_dev_delta = std::max(max_dev_delta, std::fabs(vd_next - oa.vd_prev));
                oa.vd_prev = vd_next;
            }

            for (auto& q : bjts) {
                const double vbe_raw = q.polarity_sign * (voltage_at_nl(schur_x_N, q.b) - voltage_at_nl(schur_x_N, q.e));
                const double vbc_raw = q.polarity_sign * (voltage_at_nl(schur_x_N, q.b) - voltage_at_nl(schur_x_N, q.c));
                bool lim1 = false, lim2 = false;
                const double vbe_lim = limit_pn_voltage(vbe_raw, q.vbe_prev, q.v_te, q.v_crit, lim1);
                const double vbc_lim = limit_pn_voltage(vbc_raw, q.vbc_prev, q.v_te, q.v_crit, lim2);
                any_limited = any_limited || lim1 || lim2;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vbe_lim - q.vbe_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vbc_lim - q.vbc_prev));
                q.vbe_prev = vbe_lim;
                q.vbc_prev = vbc_lim;
            }

            for (auto& q : jfets) {
                const double vgs_raw = std::clamp(voltage_at_nl(schur_x_N, q.g) - voltage_at_nl(schur_x_N, q.s), -50.0, 50.0);
                const double vds_raw = std::clamp(voltage_at_nl(schur_x_N, q.d) - voltage_at_nl(schur_x_N, q.s), -50.0, 50.0);
                bool lim = false;
                const double vgs_lim = limit_pn_voltage(vgs_raw, q.vgs_prev, kThermalVoltage, 0.7, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vgs_lim - q.vgs_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vds_raw - q.vds_prev));
                q.vgs_prev = vgs_lim;
                q.vds_prev = vds_raw;
            }

            for (auto& t : triodes) {
                const double vgk_raw = std::clamp(voltage_at_nl(schur_x_N, t.g) - voltage_at_nl(schur_x_N, t.k), -100.0, 50.0);
                const double vpk_raw = std::clamp(voltage_at_nl(schur_x_N, t.p) - voltage_at_nl(schur_x_N, t.k), -50.0, 600.0);
                bool lim = false;
                const double vgk_lim = limit_pn_voltage(vgk_raw, t.vgk_prev, 0.08, 0.5, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vgk_lim - t.vgk_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vpk_raw - t.vpk_prev));
                t.vgk_prev = vgk_lim;
                t.vpk_prev = vpk_raw;
            }

            const double max_node_delta = (schur_x_N - schur_prev_x_N).lpNorm<Eigen::Infinity>();
            if (!any_limited &&
                max_node_delta < kNewtonVoltageTol &&
                max_dev_delta < kNewtonVoltageTol) {
                break;
            }
        }

        // Back-substitute exact linear nodes: x_L = y_L - K * x_N.
        schur_x_L.noalias() = schur_y_L - schur_K * schur_x_N;
        for (Eigen::Index r = 0; r < nL; ++r) {
            solution(lin_indices[static_cast<std::size_t>(r)]) = schur_x_L(r);
        }
        for (Eigen::Index r = 0; r < nN; ++r) {
            solution(nl_indices[static_cast<std::size_t>(r)]) = schur_x_N(r);
        }
    }

    void solve_nonlinear_with_matrix(
        const Eigen::MatrixXd& lin_mat,
        const Eigen::VectorXd& rhs_in,
        int max_iters) noexcept {
        // Initialize nonlinear operating points from current solution.
        for (auto& d : diodes) {
            d.v_prev = std::clamp(
                voltage_at(solution, d.anode) - voltage_at(solution, d.cathode), -50.0, 50.0);
        }
        for (auto& oa : opamps) {
            oa.vd_prev = std::clamp(
                voltage_at(solution, oa.in_pos) - voltage_at(solution, oa.in_neg), -50.0, 50.0);
        }
        for (auto& q : bjts) {
            q.vbe_prev = std::clamp(
                q.polarity_sign * (voltage_at(solution, q.b) - voltage_at(solution, q.e)), -50.0, 50.0);
            q.vbc_prev = std::clamp(
                q.polarity_sign * (voltage_at(solution, q.b) - voltage_at(solution, q.c)), -50.0, 50.0);
        }
        for (auto& q : jfets) {
            q.vgs_prev = std::clamp(
                voltage_at(solution, q.g) - voltage_at(solution, q.s), -50.0, 50.0);
            q.vds_prev = std::clamp(
                voltage_at(solution, q.d) - voltage_at(solution, q.s), -50.0, 50.0);
        }
        for (auto& t : triodes) {
            t.vgk_prev = std::clamp(
                voltage_at(solution, t.g) - voltage_at(solution, t.k), -100.0, 50.0);
            t.vpk_prev = std::clamp(
                voltage_at(solution, t.p) - voltage_at(solution, t.k), -50.0, 600.0);
        }

        for (int iter = 0; iter < max_iters; ++iter) {
            jacobian_matrix = lin_mat;
            nr_rhs = rhs_in;
            stamp_nonlinear_devices(jacobian_matrix, nr_rhs);

            nr_lu.compute(jacobian_matrix);
            prev_solution = solution;
            solution.noalias() = nr_lu.solve(nr_rhs);

            if (!solution.allFinite()) {
                solution = prev_solution;
                break;
            }

            bool any_limited = false;
            double max_dev_delta = 0.0;

            for (auto& d : diodes) {
                const double vd_raw = voltage_at(solution, d.anode) - voltage_at(solution, d.cathode);
                bool lim = false;
                const double vd_lim = limit_pn_voltage(vd_raw, d.v_prev, d.v_te, d.v_crit, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vd_lim - d.v_prev));
                d.v_prev = vd_lim;
            }

            for (auto& oa : opamps) {
                const double vd_raw = std::clamp(
                    voltage_at(solution, oa.in_pos) - voltage_at(solution, oa.in_neg), -50.0, 50.0);
                // Scale-aware damping around the op-amp's active linear region (v_lin = rail / A_ol).
                // Moving deeper into saturation (same sign, larger |vd|) is concave in tanh() and
                // converges in 1-2 steps without damping; only damp sign flips across the linear zone
                // to prevent rail-to-rail limit-cycle oscillation.
                const double v_lin = std::max(1.0e-5, oa.rail_voltage / std::max(1.0, oa.open_loop_gain));
                double vd_next = vd_raw;
                const double diff = vd_raw - oa.vd_prev;
                if (oa.vd_prev * vd_raw < 0.0 && std::fabs(diff) > 4.0 * v_lin) {
                    // Sign flip across the active region: land inside the linear zone instead of slamming the opposite rail.
                    vd_next = std::copysign(0.5 * v_lin, vd_raw);
                    any_limited = true;
                } else if (std::fabs(vd_raw) < std::fabs(oa.vd_prev) &&
                           std::fabs(oa.vd_prev) > 4.0 * v_lin &&
                           std::fabs(vd_raw) > 2.0 * v_lin) {
                    // Exiting deep saturation: allow fast 75% contraction per step.
                    const double max_step = std::max(4.0 * v_lin, 0.75 * std::fabs(oa.vd_prev));
                    if (std::fabs(diff) > max_step) {
                        vd_next = oa.vd_prev + std::copysign(max_step, diff);
                        any_limited = true;
                    }
                }
                max_dev_delta = std::max(max_dev_delta, std::fabs(vd_next - oa.vd_prev));
                oa.vd_prev = vd_next;
            }

            for (auto& q : bjts) {
                const double vbe_raw = q.polarity_sign * (voltage_at(solution, q.b) - voltage_at(solution, q.e));
                const double vbc_raw = q.polarity_sign * (voltage_at(solution, q.b) - voltage_at(solution, q.c));
                bool lim1 = false, lim2 = false;
                const double vbe_lim = limit_pn_voltage(vbe_raw, q.vbe_prev, q.v_te, q.v_crit, lim1);
                const double vbc_lim = limit_pn_voltage(vbc_raw, q.vbc_prev, q.v_te, q.v_crit, lim2);
                any_limited = any_limited || lim1 || lim2;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vbe_lim - q.vbe_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vbc_lim - q.vbc_prev));
                q.vbe_prev = vbe_lim;
                q.vbc_prev = vbc_lim;
            }

            for (auto& q : jfets) {
                const double vgs_raw = std::clamp(voltage_at(solution, q.g) - voltage_at(solution, q.s), -50.0, 50.0);
                const double vds_raw = std::clamp(voltage_at(solution, q.d) - voltage_at(solution, q.s), -50.0, 50.0);
                bool lim = false;
                const double vgs_lim = limit_pn_voltage(vgs_raw, q.vgs_prev, kThermalVoltage, 0.7, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vgs_lim - q.vgs_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vds_raw - q.vds_prev));
                q.vgs_prev = vgs_lim;
                q.vds_prev = vds_raw;
            }

            for (auto& t : triodes) {
                const double vgk_raw = std::clamp(voltage_at(solution, t.g) - voltage_at(solution, t.k), -100.0, 50.0);
                const double vpk_raw = std::clamp(voltage_at(solution, t.p) - voltage_at(solution, t.k), -50.0, 600.0);
                bool lim = false;
                const double vgk_lim = limit_pn_voltage(vgk_raw, t.vgk_prev, 0.08, 0.5, lim);
                any_limited = any_limited || lim;
                max_dev_delta = std::max(max_dev_delta, std::fabs(vgk_lim - t.vgk_prev));
                max_dev_delta = std::max(max_dev_delta, std::fabs(vpk_raw - t.vpk_prev));
                t.vgk_prev = vgk_lim;
                t.vpk_prev = vpk_raw;
            }

            const double max_node_delta = (solution - prev_solution).lpNorm<Eigen::Infinity>();
            if (!any_limited &&
                max_node_delta < kNewtonVoltageTol &&
                max_dev_delta < kNewtonVoltageTol) {
                break;
            }
        }
    }

    void solve_dc_operating_point() {
        const auto sz = static_cast<Eigen::Index>(system_size);
        dc_solution.setZero(sz);
        dc_cap_voltages.assign(capacitors.size(), 0.0);

        if (!vcc_node.has_value()) {
            return;
        }

        // Build DC linear matrix with capacitors open-circuited.
        Eigen::MatrixXd dc_lin(sz, sz);
        stamp_static_linear(dc_lin, /*include_capacitors=*/false);
        stamp_pots(dc_lin);

        solution.setZero(sz);
        // Source-stepping from 0 -> supply_voltage guarantees convergence for nonlinear BJT/JFET bias!
        constexpr int kRampSteps = 8;
        for (int step = 1; step <= kRampSteps; ++step) {
            const double frac = static_cast<double>(step) / static_cast<double>(kRampSteps);
            base_rhs.setZero(sz);
            base_rhs(static_cast<Eigen::Index>(non_ground_nodes)) = 0.0; // Vin = 0V at DC
            base_rhs(static_cast<Eigen::Index>(non_ground_nodes + 1)) = supply_voltage * frac;

            if (!is_nonlinear()) {
                Eigen::PartialPivLU<Eigen::MatrixXd> dc_lu(dc_lin);
                solution = dc_lu.solve(base_rhs);
            } else {
                solve_nonlinear_with_matrix(dc_lin, base_rhs, 64);
            }
        }

        if (solution.allFinite()) {
            dc_solution = solution;
            for (std::size_t i = 0; i < capacitors.size(); ++i) {
                dc_cap_voltages[i] =
                    voltage_at(dc_solution, capacitors[i].node_a) -
                    voltage_at(dc_solution, capacitors[i].node_b);
            }
        }
    }
};

CircuitSolver::CircuitSolver()
    : impl_(std::make_unique<Impl>()) {}

CircuitSolver::~CircuitSolver() = default;
CircuitSolver::CircuitSolver(CircuitSolver&&) noexcept = default;
CircuitSolver& CircuitSolver::operator=(CircuitSolver&&) noexcept = default;

bool CircuitSolver::build(
    const CircuitNetlist& netlist,
    double sample_rate,
    std::string& out_error) {
    out_error.clear();
    impl_->ready = false;
    impl_->resistors.clear();
    impl_->capacitors.clear();
    impl_->pots.clear();
    impl_->diodes.clear();
    impl_->opamps.clear();
    impl_->bjts.clear();
    impl_->jfets.clear();
    impl_->triodes.clear();

    if (!(sample_rate > 0.0) || !std::isfinite(sample_rate)) {
        out_error = "CircuitSolver requires a positive finite sample rate.";
        return false;
    }

    const std::size_t n = netlist.non_ground_node_count();
    if (n == 0) {
        out_error = "Netlist has no non-ground nodes.";
        return false;
    }
    if (netlist.input_node == kGroundNodeId || netlist.input_node > n ||
        netlist.output_node == kGroundNodeId || netlist.output_node > n) {
        out_error = "Invalid input_node or output_node in netlist.";
        return false;
    }

    for (const auto& comp : netlist.components) {
        switch (comp.type) {
        case ComponentType::Resistor: {
            const auto a = comp.pin_node("a");
            const auto b = comp.pin_node("b");
            if (!a || !b || !(comp.value > 0.0)) {
                out_error = "Invalid resistor '" + comp.id + "'.";
                return false;
            }
            impl_->resistors.push_back(ResistorBranch{
                .node_a = *a,
                .node_b = *b,
                .conductance = 1.0 / comp.value,
            });
            break;
        }
        case ComponentType::Capacitor: {
            const auto a = comp.pin_node("a");
            const auto b = comp.pin_node("b");
            if (!a || !b || !(comp.value > 0.0)) {
                out_error = "Invalid capacitor '" + comp.id + "'.";
                return false;
            }
            impl_->capacitors.push_back(CapacitorBranch{
                .node_a = *a,
                .node_b = *b,
                .capacitance = comp.value,
                .g_eq = 0.0,
                .v_prev = 0.0,
                .i_prev = 0.0,
            });
            break;
        }
        case ComponentType::Potentiometer: {
            const auto cw = comp.pin_node("cw");
            const auto wiper = comp.pin_node("wiper");
            const auto ccw = comp.pin_node("ccw");
            if (!cw || !wiper || !ccw || !(comp.value > 0.0)) {
                out_error = "Invalid potentiometer '" + comp.id + "'.";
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
        case ComponentType::Diode: {
            const auto anode = comp.pin_node("anode");
            const auto cathode = comp.pin_node("cathode");
            if (!anode || !cathode ||
                !(comp.diode.saturation_current > 0.0) ||
                !(comp.diode.ideality_factor > 0.0)) {
                out_error = "Invalid diode '" + comp.id + "'.";
                return false;
            }
            const double v_te = comp.diode.ideality_factor * kThermalVoltage;
            const double is = comp.diode.saturation_current;
            const double v_crit = v_te * std::log(std::max(1.0, v_te / (1.41421356237 * is)));
            impl_->diodes.push_back(DiodeBranch{
                .anode = *anode,
                .cathode = *cathode,
                .is = is,
                .v_te = v_te,
                .v_crit = v_crit,
                .v_prev = 0.0,
            });
            break;
        }
        case ComponentType::OpAmp: {
            const double g_out = 1.0 / std::max(1.0, comp.opamp.output_impedance);
            const double g_in = 1.0 / std::max(1000.0, comp.opamp.input_impedance);
            if (comp.opamp.is_dual_dip8) {
                bool added = false;
                if (const auto ip = comp.pin_node("in_pos_a"), in = comp.pin_node("in_neg_a"), o = comp.pin_node("out_a");
                    ip && in && o) {
                    impl_->opamps.push_back(OpAmpBranch{
                        .in_pos = *ip, .in_neg = *in, .out = *o,
                        .open_loop_gain = comp.opamp.open_loop_gain,
                        .rail_voltage = comp.opamp.rail_voltage,
                        .output_conductance = g_out, .input_conductance = g_in, .vd_prev = 0.0,
                    });
                    added = true;
                }
                if (const auto ip = comp.pin_node("in_pos_b"), in = comp.pin_node("in_neg_b"), o = comp.pin_node("out_b");
                    ip && in && o) {
                    impl_->opamps.push_back(OpAmpBranch{
                        .in_pos = *ip, .in_neg = *in, .out = *o,
                        .open_loop_gain = comp.opamp.open_loop_gain,
                        .rail_voltage = comp.opamp.rail_voltage,
                        .output_conductance = g_out, .input_conductance = g_in, .vd_prev = 0.0,
                    });
                    added = true;
                }
                if (!added) {
                    out_error = "Invalid Dual DIP-8 OpAmp '" + comp.id + "'.";
                    return false;
                }
            } else {
                const auto in_pos = comp.pin_node("in_pos");
                const auto in_neg = comp.pin_node("in_neg");
                const auto out = comp.pin_node("out");
                if (!in_pos || !in_neg || !out) {
                    out_error = "Invalid opamp '" + comp.id + "'.";
                    return false;
                }
                impl_->opamps.push_back(OpAmpBranch{
                    .in_pos = *in_pos,
                    .in_neg = *in_neg,
                    .out = *out,
                    .open_loop_gain = comp.opamp.open_loop_gain,
                    .rail_voltage = comp.opamp.rail_voltage,
                    .output_conductance = g_out,
                    .input_conductance = g_in,
                    .vd_prev = 0.0,
                });
            }
            break;
        }
        case ComponentType::Bjt: {
            const auto c = comp.pin_node("c");
            const auto b = comp.pin_node("b");
            const auto e = comp.pin_node("e");
            if (!c || !b || !e) {
                out_error = "Invalid BJT '" + comp.id + "'.";
                return false;
            }
            const double is = comp.bjt.saturation_current;
            const double v_te = kThermalVoltage;
            const double v_crit = v_te * std::log(std::max(1.0, v_te / (1.41421356237 * is)));
            impl_->bjts.push_back(BjtBranch{
                .c = *c,
                .b = *b,
                .e = *e,
                .polarity_sign = (comp.bjt.polarity == BjtPolarity::Pnp) ? -1.0 : 1.0,
                .alpha_f = comp.bjt.beta_f / (comp.bjt.beta_f + 1.0),
                .alpha_r = comp.bjt.beta_r / (comp.bjt.beta_r + 1.0),
                .is = is,
                .v_te = v_te,
                .v_crit = v_crit,
                .vbe_prev = 0.0,
                .vbc_prev = 0.0,
            });
            break;
        }
        case ComponentType::Jfet: {
            const auto d = comp.pin_node("d");
            const auto g = comp.pin_node("g");
            const auto s = comp.pin_node("s");
            if (!d || !g || !s || !(comp.jfet.pinch_off_voltage < 0.0) || !(comp.jfet.idss > 0.0)) {
                out_error = "Invalid JFET '" + comp.id + "'.";
                return false;
            }
            impl_->jfets.push_back(JfetBranch{
                .d = *d,
                .g = *g,
                .s = *s,
                .vp = comp.jfet.pinch_off_voltage,
                .beta = comp.jfet.idss / (comp.jfet.pinch_off_voltage * comp.jfet.pinch_off_voltage),
                .lambda = comp.jfet.lambda,
                .vgs_prev = 0.0,
                .vds_prev = 0.0,
            });
            break;
        }
        case ComponentType::Triode: {
            const auto p = comp.pin_node("p");
            const auto g = comp.pin_node("g");
            const auto k = comp.pin_node("k");
            if (!p || !g || !k) {
                out_error = "Invalid Triode '" + comp.id + "'.";
                return false;
            }
            impl_->triodes.push_back(TriodeBranch{
                .p = *p,
                .g = *g,
                .k = *k,
                .mu = comp.triode.mu,
                .ex = comp.triode.ex,
                .kg1 = comp.triode.kg1,
                .kp = comp.triode.kp,
                .kvb = comp.triode.kvb,
                .vct = comp.triode.vct,
                .vgk_prev = 0.0,
                .vpk_prev = 0.0,
            });
            break;
        }
        }
    }

    impl_->sample_rate = sample_rate;
    impl_->supply_voltage = netlist.supply_voltage;
    impl_->non_ground_nodes = n;
    impl_->input_node = netlist.input_node;
    impl_->output_node = netlist.output_node;
    impl_->vcc_node = find_supply_rail_node(netlist);
    if (impl_->vcc_node.has_value() && *impl_->vcc_node == impl_->input_node) {
        out_error = "Supply rail node 'vcc' cannot be the same as 'input_node'.";
        return false;
    }

    impl_->voltage_source_count = impl_->vcc_node.has_value() ? 2 : 1;
    impl_->system_size = n + impl_->voltage_source_count;

    const auto sz = static_cast<Eigen::Index>(impl_->system_size);
    impl_->base_matrix.setZero(sz, sz);
    impl_->linear_matrix.setZero(sz, sz);
    impl_->jacobian_matrix.setZero(sz, sz);
    impl_->base_rhs.setZero(sz);
    impl_->nr_rhs.setZero(sz);
    impl_->solution.setZero(sz);
    impl_->prev_solution.setZero(sz);

    impl_->stamp_static_linear(impl_->base_matrix, /*include_capacitors=*/true);
    impl_->linear_matrix = impl_->base_matrix;
    impl_->stamp_pots(impl_->linear_matrix);

    impl_->jacobian_matrix = impl_->linear_matrix;
    impl_->nr_rhs.setZero(sz);
    impl_->stamp_nonlinear_devices(impl_->jacobian_matrix, impl_->nr_rhs);

    const Eigen::FullPivLU<Eigen::MatrixXd> check_lu(impl_->jacobian_matrix);
    if (!check_lu.isInvertible()) {
        out_error = "MNA Jacobian matrix is singular (check circuit topology).";
        return false;
    }

    impl_->linear_lu.compute(impl_->linear_matrix);
    impl_->nr_lu.compute(impl_->jacobian_matrix);
    impl_->init_schur_partition();
    impl_->update_schur_complement();

    impl_->solve_dc_operating_point();
    impl_->ready = true;
    reset_state();
    return true;
}

void CircuitSolver::reset_state() noexcept {
    if (impl_->dc_solution.size() == static_cast<Eigen::Index>(impl_->system_size)) {
        impl_->solution = impl_->dc_solution;
        impl_->prev_solution = impl_->dc_solution;
    } else if (impl_->solution.size() > 0) {
        impl_->solution.setZero();
        impl_->prev_solution.setZero();
    }

    for (std::size_t i = 0; i < impl_->capacitors.size(); ++i) {
        const double dc_v = (i < impl_->dc_cap_voltages.size()) ? impl_->dc_cap_voltages[i] : 0.0;
        impl_->capacitors[i].v_prev = dc_v;
        impl_->capacitors[i].v_prev2 = dc_v;
        impl_->capacitors[i].i_prev = 0.0;
    }
    for (auto& d : impl_->diodes) {
        d.v_prev = impl_->voltage_at(impl_->solution, d.anode) -
                   impl_->voltage_at(impl_->solution, d.cathode);
    }
    for (auto& oa : impl_->opamps) {
        oa.vd_prev = impl_->voltage_at(impl_->solution, oa.in_pos) -
                     impl_->voltage_at(impl_->solution, oa.in_neg);
    }
    for (auto& q : impl_->bjts) {
        q.vbe_prev = q.polarity_sign *
                     (impl_->voltage_at(impl_->solution, q.b) - impl_->voltage_at(impl_->solution, q.e));
        q.vbc_prev = q.polarity_sign *
                     (impl_->voltage_at(impl_->solution, q.b) - impl_->voltage_at(impl_->solution, q.c));
    }
    for (auto& q : impl_->jfets) {
        q.vgs_prev = impl_->voltage_at(impl_->solution, q.g) - impl_->voltage_at(impl_->solution, q.s);
        q.vds_prev = impl_->voltage_at(impl_->solution, q.d) - impl_->voltage_at(impl_->solution, q.s);
    }
    for (auto& t : impl_->triodes) {
        t.vgk_prev = impl_->voltage_at(impl_->solution, t.g) - impl_->voltage_at(impl_->solution, t.k);
        t.vpk_prev = impl_->voltage_at(impl_->solution, t.p) - impl_->voltage_at(impl_->solution, t.k);
    }
}

bool CircuitSolver::set_pot_position(std::size_t pot_index, double position) noexcept {
    if (!impl_->ready || pot_index >= impl_->pots.size()) {
        return false;
    }
    const double clamped = std::clamp(position, 0.0, 1.0);
    if (std::fabs(impl_->pots[pot_index].position - clamped) <= 1.0e-7) {
        return true;
    }
    impl_->pots[pot_index].position = clamped;
    impl_->update_pots_and_factorize_rt();
    return true;
}

double CircuitSolver::process_sample(double input_voltage) noexcept {
    if (!impl_->ready || !std::isfinite(input_voltage)) {
        return 0.0;
    }

    impl_->base_rhs.setZero();

    const bool use_bdf2 = impl_->is_nonlinear();
    for (const auto& c : impl_->capacitors) {
        // BDF2 (L-stable, 2nd-order, zero Nyquist ringing):
        //   i_c[n] = (1.5*fs*C)*v[n] - fs*C*(2*v[n-1] - 0.5*v[n-2])
        //          = g_eq * v[n] - (g_eq / 3) * (4*v[n-1] - v[n-2])
        // Trapezoidal (linear circuits):
        //   i_c[n] = g_eq * v[n] - (g_eq * v[n-1] + i_c[n-1])
        const double i_eq = use_bdf2
                                ? ((c.g_eq / 3.0) * (4.0 * c.v_prev - c.v_prev2))
                                : (c.g_eq * c.v_prev + c.i_prev);
        if (c.node_a != kGroundNodeId) {
            impl_->base_rhs(static_cast<Eigen::Index>(c.node_a - 1)) += i_eq;
        }
        if (c.node_b != kGroundNodeId) {
            impl_->base_rhs(static_cast<Eigen::Index>(c.node_b - 1)) -= i_eq;
        }
    }

    impl_->base_rhs(static_cast<Eigen::Index>(impl_->non_ground_nodes)) = input_voltage;
    if (impl_->vcc_node.has_value()) {
        impl_->base_rhs(static_cast<Eigen::Index>(impl_->non_ground_nodes + 1)) =
            impl_->supply_voltage;
    }

    if (!use_bdf2) {
        impl_->solution.noalias() = impl_->linear_lu.solve(impl_->base_rhs);
    } else if (impl_->use_schur) {
        impl_->solve_nonlinear_schur(impl_->base_rhs, kMaxNewtonIterations);
    } else {
        impl_->solve_nonlinear_with_matrix(impl_->linear_matrix, impl_->base_rhs, kMaxNewtonIterations);
    }

    for (auto& c : impl_->capacitors) {
        const double v_now = impl_->voltage_at(impl_->solution, c.node_a) -
                             impl_->voltage_at(impl_->solution, c.node_b);
        if (use_bdf2) {
            if (std::isfinite(v_now)) {
                c.v_prev2 = c.v_prev;
                c.v_prev = (std::fabs(v_now) < 1.0e-20) ? 0.0 : v_now;
            } else {
                c.v_prev2 = 0.0;
                c.v_prev = 0.0;
            }
        } else {
            const double i_eq = c.g_eq * c.v_prev + c.i_prev;
            const double i_now = c.g_eq * v_now - i_eq;
            if (std::isfinite(v_now) && std::isfinite(i_now)) {
                c.v_prev = (std::fabs(v_now) < 1.0e-20) ? 0.0 : v_now;
                c.i_prev = (std::fabs(i_now) < 1.0e-20) ? 0.0 : i_now;
            } else {
                c.v_prev = 0.0;
                c.i_prev = 0.0;
            }
        }
    }

    const double v_out = impl_->voltage_at(impl_->solution, impl_->output_node);
    if (!std::isfinite(v_out) || std::fabs(v_out) < 1.0e-20) {
        return 0.0;
    }
    return v_out;
}

double CircuitSolver::node_voltage(NodeId node_id) const noexcept {
    if (!impl_->ready) {
        return 0.0;
    }
    return impl_->voltage_at(impl_->solution, node_id);
}

bool CircuitSolver::is_ready() const noexcept {
    return impl_->ready;
}

bool CircuitSolver::is_nonlinear() const noexcept {
    return impl_->ready && impl_->is_nonlinear();
}

double CircuitSolver::sample_rate() const noexcept {
    return impl_->sample_rate;
}

std::size_t CircuitSolver::potentiometer_count() const noexcept {
    return impl_->pots.size();
}

} // namespace tonegrid::dsp::spice
