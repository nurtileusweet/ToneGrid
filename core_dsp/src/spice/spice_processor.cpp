#include "tonegrid/dsp/spice/spice_processor.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "tonegrid/dsp/spice/circuit_solver.hpp"

namespace tonegrid::dsp::spice {

namespace {

[[nodiscard]] inline float sanitize_spice_sample(double x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    if (std::fabs(x) < 1.0e-20) {
        return 0.0f;
    }
    return static_cast<float>(x);
}

bool build_prepared_from_netlist(
    CircuitNetlist netlist,
    double sample_rate,
    SpiceProcessor::PreparedCircuit& out_circuit,
    std::string& out_error);

} // namespace

struct AllpassSection {
    double a = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;

    [[nodiscard]] inline double process(double x) noexcept {
        const double y = a * (x - y1) + x1;
        x1 = x;
        y1 = y;
        return y;
    }

    void reset() noexcept {
        x1 = 0.0;
        y1 = 0.0;
    }
};

// 2x Polyphase IIR Half-Band Oversampler (HIIR 4-section, >55 dB stopband attenuation,
// flat passband to 0.45*fs, zero allocations, ~1.5 samples latency).
struct HalfBand2x {
    // Standard 2+2 polyphase half-band allpass coefficients.
    AllpassSection up_even[2]{{0.07986642623635751, 0.0, 0.0}, {0.5453536510711322, 0.0, 0.0}};
    AllpassSection up_odd[2]{{0.28382934487410993, 0.0, 0.0}, {0.8344118914807379, 0.0, 0.0}};
    AllpassSection dn_even[2]{{0.07986642623635751, 0.0, 0.0}, {0.5453536510711322, 0.0, 0.0}};
    AllpassSection dn_odd[2]{{0.28382934487410993, 0.0, 0.0}, {0.8344118914807379, 0.0, 0.0}};

    inline void upsample(double x, double& out0, double& out1) noexcept {
        double e = up_even[0].process(x);
        e = up_even[1].process(e);
        double o = up_odd[0].process(x);
        o = up_odd[1].process(o);
        out0 = e;
        out1 = o;
    }

    [[nodiscard]] inline double downsample(double y0, double y1) noexcept {
        double e = dn_even[0].process(y1);
        e = dn_even[1].process(e);
        double o = dn_odd[0].process(y0);
        o = dn_odd[1].process(o);
        return 0.5 * (e + o);
    }
};

struct SpiceProcessor::CircuitSlot {
    static_assert(std::atomic<float>::is_always_lock_free,
                  "CircuitSlot requires lock-free atomic<float>");

    CircuitSolver solver;
    bool oversample_2x = false;
    HalfBand2x halfband;
    std::size_t pot_count = 0;
    double dc_output_offset = 0.0; // Uncoupled DC resting voltage on output_node (0.0 when AC-coupled)

    // UI writes target_positions; audio thread smoothly tracks smoothed_positions.
    std::array<std::atomic<float>, SpiceProcessor::kMaxPotentiometers> target_positions{};
    std::array<double, SpiceProcessor::kMaxPotentiometers> smoothed_positions{};
};

namespace {

bool build_prepared_from_netlist(
    CircuitNetlist netlist,
    double sample_rate,
    SpiceProcessor::PreparedCircuit& out_circuit,
    std::string& out_error) {
    out_circuit = SpiceProcessor::PreparedCircuit{};
    const double target_sr = (sample_rate > 0.0) ? sample_rate : 48000.0;

    const auto pot_indices = netlist.potentiometer_indices();
    if (pot_indices.size() > SpiceProcessor::kMaxPotentiometers) {
        out_error = "Circuit exceeds maximum supported potentiometers (" +
                    std::to_string(SpiceProcessor::kMaxPotentiometers) + ").";
        return false;
    }

    const bool has_nonlinear = std::any_of(
        netlist.components.begin(),
        netlist.components.end(),
        [](const Component& c) {
            return c.type == ComponentType::Diode ||
                   c.type == ComponentType::OpAmp ||
                   c.type == ComponentType::Bjt ||
                   c.type == ComponentType::Jfet ||
                   c.type == ComponentType::Triode;
        });

    auto slot = std::make_unique<SpiceProcessor::CircuitSlot>();
    slot->oversample_2x = has_nonlinear;
    const double solver_sr = has_nonlinear ? (target_sr * 2.0) : target_sr;
    if (!slot->solver.build(netlist, solver_sr, out_error)) {
        return false;
    }
    const double resting_dc = slot->solver.node_voltage(netlist.output_node);
    if (std::isfinite(resting_dc) && std::fabs(resting_dc) > 0.02) {
        slot->dc_output_offset = resting_dc;
    }

    slot->pot_count = pot_indices.size();
    SpiceCircuitInfo info{
        .loaded = true,
        .name = netlist.name,
        .node_count = netlist.non_ground_node_count(),
        .component_count = netlist.components.size(),
        .pots = {},
    };
    info.pots.reserve(pot_indices.size());

    for (std::size_t i = 0; i < pot_indices.size(); ++i) {
        const auto& comp = netlist.components[pot_indices[i]];
        const double pos = std::clamp(comp.pot.position, 0.0, 1.0);
        slot->target_positions[i].store(static_cast<float>(pos), std::memory_order_relaxed);
        slot->smoothed_positions[i] = pos;
        info.pots.push_back(SpicePotInfo{
            .id = comp.id,
            .label = comp.pot.label,
            .default_position = pos,
        });
    }

    out_circuit.slot = std::move(slot);
    out_circuit.netlist = std::move(netlist);
    out_circuit.info = std::move(info);
    out_circuit.prepared_sample_rate = target_sr;
    return true;
}

} // namespace

SpiceProcessor::PreparedCircuit::PreparedCircuit() = default;
SpiceProcessor::PreparedCircuit::~PreparedCircuit() = default;
SpiceProcessor::PreparedCircuit::PreparedCircuit(PreparedCircuit&&) noexcept = default;
SpiceProcessor::PreparedCircuit& SpiceProcessor::PreparedCircuit::operator=(PreparedCircuit&&) noexcept = default;

bool SpiceProcessor::PreparedCircuit::valid() const noexcept {
    return slot != nullptr && slot->solver.is_ready();
}

SpiceProcessor::SpiceProcessor() = default;

SpiceProcessor::~SpiceProcessor() {
    active_slot_.store(nullptr, std::memory_order_release);
    owned_slot_.reset();
    retired_slots_.clear();
}

bool SpiceProcessor::prepare_from_json(
    std::string_view json_text,
    double sample_rate,
    PreparedCircuit& out_circuit,
    std::string& out_error) {
    CircuitNetlist netlist;
    if (!parse_netlist_json(json_text, netlist, out_error)) {
        return false;
    }
    return build_prepared_from_netlist(std::move(netlist), sample_rate, out_circuit, out_error);
}

bool SpiceProcessor::prepare_from_file(
    const std::filesystem::path& file_path,
    double sample_rate,
    PreparedCircuit& out_circuit,
    std::string& out_error) {
    CircuitNetlist netlist;
    if (!parse_netlist_file(file_path, netlist, out_error)) {
        return false;
    }
    return build_prepared_from_netlist(std::move(netlist), sample_rate, out_circuit, out_error);
}

void SpiceProcessor::prepare(double sample_rate) {
    sample_rate_ = (sample_rate > 0.0) ? sample_rate : 48000.0;
    if (owned_slot_ && !owned_netlist_.components.empty()) {
        // Preserve current user potentiometer positions across device sample-rate rebuilds.
        std::array<float, kMaxPotentiometers> saved_pos{};
        const std::size_t saved_count = owned_slot_->pot_count;
        for (std::size_t i = 0; i < saved_count; ++i) {
            saved_pos[i] = owned_slot_->target_positions[i].load(std::memory_order_relaxed);
        }

        PreparedCircuit rebuilt;
        std::string ignored_err;
        if (build_prepared_from_netlist(owned_netlist_, sample_rate_, rebuilt, ignored_err)) {
            for (std::size_t i = 0; i < std::min(saved_count, rebuilt.slot->pot_count); ++i) {
                rebuilt.slot->target_positions[i].store(saved_pos[i], std::memory_order_relaxed);
                rebuilt.slot->smoothed_positions[i] = static_cast<double>(saved_pos[i]);
                rebuilt.slot->solver.set_pot_position(i, static_cast<double>(saved_pos[i]));
            }
            publish_slot(std::move(rebuilt.slot), std::move(rebuilt.info));
        }
    }
    last_audio_slot_ = owned_slot_.get();
    swap_fade_progress_ = 1.0f;
    swap_from_sample_ = 0.0f;
    last_output_sample_ = 0.0f;
    reclaim_all_stopped();
}

void SpiceProcessor::install_prepared(PreparedCircuit&& prepared) {
    if (!prepared.valid()) {
        return;
    }

    if (std::fabs(prepared.prepared_sample_rate - sample_rate_) > 1.0) {
        PreparedCircuit rebuilt;
        std::string ignored_err;
        if (build_prepared_from_netlist(prepared.netlist, sample_rate_, rebuilt, ignored_err)) {
            prepared = std::move(rebuilt);
        }
    }

    owned_netlist_ = std::move(prepared.netlist);
    publish_slot(std::move(prepared.slot), std::move(prepared.info));
}

bool SpiceProcessor::load_from_json(std::string_view json_text, std::string& out_error) {
    PreparedCircuit prepared;
    if (!prepare_from_json(json_text, sample_rate_, prepared, out_error)) {
        return false;
    }
    install_prepared(std::move(prepared));
    return true;
}

bool SpiceProcessor::load_from_file(const std::filesystem::path& file_path, std::string& out_error) {
    PreparedCircuit prepared;
    if (!prepare_from_file(file_path, sample_rate_, prepared, out_error)) {
        return false;
    }
    install_prepared(std::move(prepared));
    return true;
}

void SpiceProcessor::unload() {
    owned_netlist_ = CircuitNetlist{};
    publish_slot(nullptr, SpiceCircuitInfo{});
}

void SpiceProcessor::set_pot_position(std::size_t pot_index, float position_0_to_1) noexcept {
    if (!owned_slot_ || pot_index >= owned_slot_->pot_count) {
        return;
    }
    owned_slot_->target_positions[pot_index].store(
        std::clamp(position_0_to_1, 0.0f, 1.0f),
        std::memory_order_relaxed);
}

float SpiceProcessor::pot_position(std::size_t pot_index) const noexcept {
    if (!owned_slot_ || pot_index >= owned_slot_->pot_count) {
        return 0.5f;
    }
    return owned_slot_->target_positions[pot_index].load(std::memory_order_relaxed);
}

void SpiceProcessor::publish_slot(std::unique_ptr<CircuitSlot> new_slot, SpiceCircuitInfo new_info) {
    CircuitSlot* new_ptr = new_slot.get();
    active_slot_.store(new_ptr, std::memory_order_release);

    if (owned_slot_) {
        const std::uint64_t epoch_now = completed_epoch_.load(std::memory_order_acquire);
        retired_slots_.push_back(RetiredSlot{
            .slot = std::move(owned_slot_),
            .retire_after_epoch = epoch_now + 2,
        });
    }

    owned_slot_ = std::move(new_slot);
    info_ = std::move(new_info);
    reclaim_retired();
}

void SpiceProcessor::reclaim_retired() noexcept {
    if (retired_slots_.empty()) {
        return;
    }
    const std::uint64_t current_epoch = completed_epoch_.load(std::memory_order_acquire);
    std::erase_if(retired_slots_, [current_epoch](const RetiredSlot& entry) {
        return current_epoch >= entry.retire_after_epoch;
    });
}

void SpiceProcessor::reclaim_all_stopped() noexcept {
    retired_slots_.clear();
}

SpiceCircuitInfo SpiceProcessor::info() const {
    return info_;
}

void SpiceProcessor::advance_epoch_bypassed(float last_output_sample) noexcept {
    last_audio_slot_ = active_slot_.load(std::memory_order_acquire);
    swap_fade_progress_ = 1.0f;
    last_output_sample_ = last_output_sample;
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

void SpiceProcessor::process_mono_in_place(
    float* mono_samples,
    std::uint32_t frame_count,
    double sample_rate) noexcept {
    if (mono_samples == nullptr || frame_count == 0) {
        return;
    }

    CircuitSlot* slot = active_slot_.load(std::memory_order_acquire);
    if (slot != last_audio_slot_) {
        last_audio_slot_ = slot;
        swap_fade_progress_ = 0.0f;
        swap_from_sample_ = last_output_sample_;
    }

    const double sr = (sample_rate > 0.0) ? sample_rate : 48000.0;

    if (slot != nullptr && slot->solver.is_ready()) {
        // Process in small sub-blocks so live pot movement is smooth with negligible LU cost.
        const double pot_smooth =
            1.0 - std::exp(-static_cast<double>(kPotUpdateSubBlock) / std::max(1.0, sr * 0.008));

        std::uint32_t offset = 0;
        while (offset < frame_count) {
            const std::uint32_t sub = std::min(frame_count - offset, kPotUpdateSubBlock);

            for (std::size_t p = 0; p < slot->pot_count; ++p) {
                const double target =
                    static_cast<double>(slot->target_positions[p].load(std::memory_order_relaxed));
                const double diff = target - slot->smoothed_positions[p];
                if (std::fabs(diff) > 1.0e-5) {
                    slot->smoothed_positions[p] =
                        (std::fabs(diff) < 5.0e-4) ? target
                                                   : (slot->smoothed_positions[p] + diff * pot_smooth);
                    slot->solver.set_pot_position(p, slot->smoothed_positions[p]);
                }
            }

            const double dc_off = slot->dc_output_offset;
            if (slot->oversample_2x) {
                for (std::uint32_t i = 0; i < sub; ++i) {
                    double u0 = 0.0;
                    double u1 = 0.0;
                    slot->halfband.upsample(static_cast<double>(mono_samples[offset + i]), u0, u1);
                    const double y0 = slot->solver.process_sample(u0) - dc_off;
                    const double y1 = slot->solver.process_sample(u1) - dc_off;
                    const double v_out = slot->halfband.downsample(y0, y1);
                    mono_samples[offset + i] = sanitize_spice_sample(v_out);
                }
            } else {
                for (std::uint32_t i = 0; i < sub; ++i) {
                    const double v_out = slot->solver.process_sample(
                        static_cast<double>(mono_samples[offset + i])) - dc_off;
                    mono_samples[offset + i] = sanitize_spice_sample(v_out);
                }
            }

            offset += sub;
        }
    }

    // Smooth ~5 ms anti-click transition on circuit hot-swap or unload.
    if (swap_fade_progress_ < 1.0f) {
        const float step = 1.0f / std::max(1.0f, static_cast<float>(sr * 0.005));
        for (std::uint32_t i = 0; i < frame_count; ++i) {
            if (swap_fade_progress_ >= 1.0f) {
                break;
            }
            const float t = swap_fade_progress_;
            mono_samples[i] = swap_from_sample_ * (1.0f - t) + mono_samples[i] * t;
            swap_fade_progress_ = std::min(1.0f, swap_fade_progress_ + step);
        }
    }

    last_output_sample_ = mono_samples[frame_count - 1];
    completed_epoch_.fetch_add(1, std::memory_order_release);
}

} // namespace tonegrid::dsp::spice
