#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "tonegrid/dsp/spice/netlist.hpp"

namespace tonegrid::dsp::spice {

struct SpicePotInfo {
    std::string id;
    std::string label;
    double default_position = 0.5;
};

struct SpiceCircuitInfo {
    bool loaded = false;
    std::string name;
    std::size_t node_count = 0;
    std::size_t component_count = 0;
    std::vector<SpicePotInfo> pots;
};

struct ProbeNodeReading {
    float dc_bias_v = 0.0f;
    float vpp = 0.0f;
    float v_min = 0.0f;
    float v_max = 0.0f;
    bool clipping = false;
};

struct ProbeSnapshot {
    static constexpr std::size_t kMaxNodes = 64;
    static constexpr std::size_t kWaveSize = 256;

    std::size_t node_count = 0;
    NodeId active_probe_node = kGroundNodeId;
    std::array<ProbeNodeReading, kMaxNodes> nodes{};
    std::array<float, kWaveSize> waveform{};
};

// Lock-free, real-time safe SPICE pedal processor for the audio thread.
// Supports off-thread circuit preparation, atomic hot-swap with anti-click crossfade,
// and real-time smoothed potentiometer control with zero allocations in the audio callback.
class SpiceProcessor {
public:
    static constexpr std::size_t kMaxPotentiometers = 16;
    static constexpr std::uint32_t kPotUpdateSubBlock = 32;

    struct CircuitSlot;

    struct PreparedCircuit {
        std::unique_ptr<CircuitSlot> slot;
        CircuitNetlist netlist{};
        SpiceCircuitInfo info{};
        double prepared_sample_rate = 48000.0;

        PreparedCircuit();
        ~PreparedCircuit();
        PreparedCircuit(PreparedCircuit&&) noexcept;
        PreparedCircuit& operator=(PreparedCircuit&&) noexcept;
        PreparedCircuit(const PreparedCircuit&) = delete;
        PreparedCircuit& operator=(const PreparedCircuit&) = delete;

        [[nodiscard]] bool valid() const noexcept;
    };

    SpiceProcessor();
    ~SpiceProcessor();

    SpiceProcessor(const SpiceProcessor&) = delete;
    SpiceProcessor& operator=(const SpiceProcessor&) = delete;

    // Background-thread safe builders (touch zero shared state).
    [[nodiscard]] static bool prepare_from_netlist(
        CircuitNetlist netlist,
        double sample_rate,
        PreparedCircuit& out_circuit,
        std::string& out_error);

    [[nodiscard]] static bool prepare_from_json(
        std::string_view json_text,
        double sample_rate,
        PreparedCircuit& out_circuit,
        std::string& out_error);

    [[nodiscard]] static bool prepare_from_file(
        const std::filesystem::path& file_path,
        double sample_rate,
        PreparedCircuit& out_circuit,
        std::string& out_error);

    // Call ONLY when audio stream is stopped (or before starting).
    void prepare(double sample_rate);

    // UI thread: instantaneously installs a pre-prepared circuit via atomic pointer swap.
    void install_prepared(PreparedCircuit&& prepared);

    // Convenience synchronous loaders.
    bool load_from_json(std::string_view json_text, std::string& out_error);
    bool load_from_file(const std::filesystem::path& file_path, std::string& out_error);
    void unload();

    // Lock-free real-time potentiometer control (safe from UI thread while audio is running).
    void set_pot_position(std::size_t pot_index, float position_0_to_1) noexcept;
    [[nodiscard]] float pot_position(std::size_t pot_index) const noexcept;

    // Lock-free Dying Battery / Voltage Sag control (safe from UI thread while audio is running).
    void set_battery_sag(float volts_on_9v_scale, float sag_ohms) noexcept;
    [[nodiscard]] float battery_voltage() const noexcept {
        return battery_voltage_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] float battery_sag_ohms() const noexcept {
        return battery_sag_ohms_.load(std::memory_order_relaxed);
    }

    // Lock-free Virtual Probe control (DC bias voltmeter + node oscilloscope + voltage heatmap).
    void set_probe_node(NodeId node_id) noexcept {
        probe_node_.store(node_id, std::memory_order_relaxed);
    }
    [[nodiscard]] NodeId probe_node() const noexcept {
        return probe_node_.load(std::memory_order_relaxed);
    }
    void get_probe_snapshot(ProbeSnapshot& out) const noexcept;

    // UI thread memory reclamation for swapped-out circuits.
    void reclaim_retired() noexcept;
    void reclaim_all_stopped() noexcept;

    [[nodiscard]] SpiceCircuitInfo info() const;
    [[nodiscard]] bool is_loaded_rt() const noexcept {
        return active_slot_.load(std::memory_order_acquire) != nullptr;
    }
    [[nodiscard]] const CircuitNetlist& netlist() const noexcept { return owned_netlist_; }

    // Audio thread ONLY: strictly lock-free and allocation-free.
    void process_mono_in_place(
        float* mono_samples,
        std::uint32_t frame_count,
        double sample_rate) noexcept;

    void advance_epoch_bypassed(float last_output_sample) noexcept;

private:
    struct RetiredSlot {
        std::unique_ptr<CircuitSlot> slot;
        std::uint64_t retire_after_epoch = 0;
    };

    static_assert(std::atomic<CircuitSlot*>::is_always_lock_free,
                  "SpiceProcessor requires lock-free atomic pointer");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "SpiceProcessor requires lock-free atomic<uint64_t>");

    void publish_slot(std::unique_ptr<CircuitSlot> new_slot, SpiceCircuitInfo new_info);

    double sample_rate_ = 48000.0;
    SpiceCircuitInfo info_{};
    CircuitNetlist owned_netlist_{};

    // UI thread owned memory.
    std::unique_ptr<CircuitSlot> owned_slot_;
    std::vector<RetiredSlot> retired_slots_;

    // Shared lock-free atomics between UI and audio thread.
    std::atomic<CircuitSlot*> active_slot_{nullptr};
    std::atomic<std::uint64_t> completed_epoch_{0};
    std::atomic<float> battery_voltage_{9.0f};
    std::atomic<float> battery_sag_ohms_{0.0f};
    std::atomic<NodeId> probe_node_{kGroundNodeId};

    // Audio-thread-only anti-click crossfade state.
    CircuitSlot* last_audio_slot_ = nullptr;
    float swap_fade_progress_ = 1.0f;
    float swap_from_sample_ = 0.0f;
    float last_output_sample_ = 0.0f;
    float last_applied_battery_v_ = 9.0f;
    float last_applied_sag_ohms_ = 0.0f;
};

} // namespace tonegrid::dsp::spice
