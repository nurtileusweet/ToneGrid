#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace tonegrid::ui {

struct IcPinInfo {
    int number = 0;
    std::string name;
    std::string role;
    std::string description;
};

struct IcSpec {
    std::string model;
    std::string category;
    std::string package;
    std::string description;
    double open_loop_gain = 1.0e5;
    double rail_headroom_v = 1.5;
    double input_impedance_ohm = 1.0e9;
    double output_impedance_ohm = 50.0;
    std::vector<IcPinInfo> pins;
};

// Loads assets/components_db.json (with built-in fallback if file is absent).
void load_ic_database(const char* assets_dir);

[[nodiscard]] const std::vector<IcSpec>& ic_database();
[[nodiscard]] const IcSpec* find_ic_spec(std::string_view model);

// Resolves a human-readable pin tooltip (e.g. "Pin 1: OUT A — Channel A Output")
// for either DIP-8 pin numbers ("1".."8") or logical pin names ("in_pos", "in_neg", "out").
[[nodiscard]] std::string describe_ic_pin(std::string_view model, std::string_view pin_name);

} // namespace tonegrid::ui
