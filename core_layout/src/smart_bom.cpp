#include "tonegrid/layout/smart_bom.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

namespace tonegrid::layout {

namespace {

constexpr std::array<double, 12> kE12 = {
    1.0, 1.2, 1.5, 1.8, 2.2, 2.7, 3.3, 3.9, 4.7, 5.6, 6.8, 8.2
};

double nearest_e12(double v) {
    if (!(v > 0.0)) return 1000.0;
    const double exp10 = std::floor(std::log10(v));
    const double dec = std::pow(10.0, exp10);
    const double m = v / dec;
    double best = kE12[0] * dec;
    double best_d = std::fabs(m - kE12[0]);
    for (double x : kE12) {
        if (std::fabs(m - x) < best_d) {
            best_d = std::fabs(m - x);
            best = x * dec;
        }
    }
    if (std::fabs(m - 10.0) < best_d) best = 10.0 * dec;
    return best;
}

std::string suggest_substitution(const std::string& type, const std::string& raw_val) {
    if (type != "R" && type != "C") return {};
    double val = 0.0;
    if (!parse_engineering_value(raw_val, val) || !(val > 0.0)) return {};

    const double e12 = nearest_e12(val);
    const double rel = std::fabs(val - e12) / val;
    if (rel <= 0.03) return {}; // Already standard E12

    if (type == "R") {
        // Suggest 2-resistor series combination (smaller E12 + remainder E12)
        const double lower = (e12 <= val) ? e12 : nearest_e12(val * 0.8);
        const double rem = val - lower;
        if (rem > 0.0) {
            const double second = nearest_e12(rem);
            return format_engineering_pretty("R", lower) + " + " +
                   format_engineering_pretty("R", second) + " (series)";
        }
    } else if (type == "C") {
        // Capacitors add in parallel!
        const double lower = (e12 <= val) ? e12 : nearest_e12(val * 0.78);
        const double rem = val - lower;
        if (rem > 0.0) {
            const double second = nearest_e12(rem);
            return format_engineering_pretty("C", lower) + " || " +
                   format_engineering_pretty("C", second) + " (parallel)";
        }
    }
    return "Nearest E12: " + format_engineering_pretty(type, e12);
}

double estimate_unit_price(const std::string& type, const std::string& footprint) {
    if (type == "R") return 0.05;
    if (type == "C") return (footprint == "ELECTROLYTIC") ? 0.18 : 0.25;
    if (type == "Diode") return 0.08;
    if (type == "Pot") return 1.15;
    if (type == "OpAmp" || type == "IC") return 0.90; // IC + DIP-8 socket
    if (type == "BJT") return 0.15;
    if (type == "JFET") return 0.85;
    if (type == "Tube") return 18.00;
    return 0.50;
}

std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '\"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('\"');
    return out;
}

} // namespace

SmartBomReport generate_smart_bom(const PsimProject& project) {
    SmartBomReport rep{};
    rep.project_name = project.meta.name.empty() ? "ToneGrid Pedal" : project.meta.name;

    struct GroupKey {
        std::string type;
        std::string val;
        std::string fp;
        bool operator<(const GroupKey& o) const {
            if (type != o.type) return type < o.type;
            if (val != o.val) return val < o.val;
            return fp < o.fp;
        }
    };

    std::map<GroupKey, SmartBomItem> grouped;
    for (const auto& c : project.components) {
        const std::string raw_v = c.value.empty() ? c.model : c.value;
        const std::string pretty = format_value_pretty(c.type, raw_v);
        const std::string fp = c.footprint.empty() ? infer_default_footprint(c.type, raw_v) : c.footprint;
        GroupKey key{c.type, pretty, fp};

        auto& item = grouped[key];
        if (item.quantity == 0) {
            item.type = c.type;
            item.value_display = pretty;
            item.footprint = fp;
            item.unit_price_usd = estimate_unit_price(c.type, fp);
            item.substitution_hint = suggest_substitution(c.type, raw_v);
        }
        item.quantity++;
        item.designators.push_back(c.id);
    }

    for (auto& [_, item] : grouped) {
        rep.total_parts += item.quantity;
        rep.estimated_parts_usd += item.unit_price_usd * static_cast<double>(item.quantity);
        rep.items.push_back(std::move(item));
    }

    rep.estimated_total_usd = rep.estimated_parts_usd + rep.estimated_hardware_usd;
    return rep;
}

std::string export_smart_bom_csv(const SmartBomReport& report, BomStoreFormat store) {
    std::ostringstream s;
    switch (store) {
    case BomStoreFormat::TaydaCsv:
        s << "Quantity,Part Type,Value / Model,Package,Designators,Notes\n";
        break;
    case BomStoreFormat::MouserCsv:
        s << "Mfr Part / Search,Quantity,Reference Designators,Package,Substitution\n";
        break;
    case BomStoreFormat::DigiKeyCsv:
        s << "Quantity,Customer Reference,Description,Package,Alt Suggestion\n";
        break;
    case BomStoreFormat::ChipDipCsv:
        s << "Количество,Тип,Номинал,Корпус,Позиции,Замена\n";
        break;
    }

    for (const auto& item : report.items) {
        std::string des;
        for (std::size_t i = 0; i < item.designators.size(); ++i) {
            if (i > 0) des += " ";
            des += item.designators[i];
        }
        switch (store) {
        case BomStoreFormat::TaydaCsv:
            s << item.quantity << ","
              << csv_escape(item.type) << ","
              << csv_escape(item.value_display) << ","
              << csv_escape(item.footprint) << ","
              << csv_escape(des) << ","
              << csv_escape(item.substitution_hint) << "\n";
            break;
        case BomStoreFormat::MouserCsv:
            s << csv_escape(item.type + " " + item.value_display + " " + item.footprint) << ","
              << item.quantity << ","
              << csv_escape(des) << ","
              << csv_escape(item.footprint) << ","
              << csv_escape(item.substitution_hint) << "\n";
            break;
        case BomStoreFormat::DigiKeyCsv:
            s << item.quantity << ","
              << csv_escape(des) << ","
              << csv_escape(item.type + " " + item.value_display) << ","
              << csv_escape(item.footprint) << ","
              << csv_escape(item.substitution_hint) << "\n";
            break;
        case BomStoreFormat::ChipDipCsv:
            s << item.quantity << ","
              << csv_escape(item.type) << ","
              << csv_escape(item.value_display) << ","
              << csv_escape(item.footprint) << ","
              << csv_escape(des) << ","
              << csv_escape(item.substitution_hint) << "\n";
            break;
        }
    }
    return s.str();
}

} // namespace tonegrid::layout
