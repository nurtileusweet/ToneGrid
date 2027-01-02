#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tonegrid/layout/psim_project.hpp"

namespace tonegrid::layout {

enum class BomStoreFormat : std::uint8_t {
    TaydaCsv = 0,
    MouserCsv = 1,
    DigiKeyCsv = 2,
    ChipDipCsv = 3,
};

struct SmartBomItem {
    std::string type;
    std::string value_display;
    std::string footprint;
    std::vector<std::string> designators;
    int quantity = 0;
    double unit_price_usd = 0.0;
    std::string substitution_hint; // e.g. "4.7k + 100R (series)" when non-standard
};

struct SmartBomReport {
    std::string project_name;
    std::vector<SmartBomItem> items;
    int total_parts = 0;
    double estimated_parts_usd = 0.0;
    double estimated_hardware_usd = 14.50; // Enclosure + jacks + 3PDT + DC jack + knobs
    double estimated_total_usd = 0.0;
};

// Generates a grouped Smart BOM with E12 substitution hints and estimated DIY build budget.
[[nodiscard]] SmartBomReport generate_smart_bom(const PsimProject& project);

// Exports the Smart BOM as a store-ready CSV (Tayda / Mouser / DigiKey / Chip & Dip).
[[nodiscard]] std::string export_smart_bom_csv(
    const SmartBomReport& report,
    BomStoreFormat store);

} // namespace tonegrid::layout
