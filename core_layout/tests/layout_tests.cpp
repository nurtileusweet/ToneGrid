#include <iostream>
#include <random>

#include "tonegrid/layout/auto_router.hpp"
#include "tonegrid/layout/board.hpp"
#include "tonegrid/layout/enclosure_designer.hpp"
#include "tonegrid/layout/psim_project.hpp"
#include "tonegrid/layout/qr_code.hpp"
#include "tonegrid/layout/smart_bom.hpp"
#include "tonegrid/layout/svg_exporter.hpp"
#include "tonegrid/layout/validator.hpp"

int main() {
    using namespace tonegrid::layout;

    // Simple RC low-pass netlist: R1(in -> out), C1(out -> 0)
    LayoutNetlist rc_netlist;
    rc_netlist.name = "Simple RC Filter";
    rc_netlist.external_nets = {"in", "out", "0"};
    rc_netlist.components = {
        LayoutComponentSpec{
            .id = "R1",
            .type = "R",
            .value_label = "10k",
            .pins = {{"a", "in"}, {"b", "out"}},
        },
        LayoutComponentSpec{
            .id = "C1",
            .type = "C",
            .value_label = "47nF",
            .pins = {{"a", "out"}, {"b", "0"}},
        },
    };

    // 1. Valid manual Stripboard layout (row 0 = in, row 1 = out, row 2 = 0)
    {
        Board vero = Board::create_stripboard(10, 5);
        vero.add_terminal({"in", {0, 0}});
        vero.add_terminal({"out", {0, 1}});
        vero.add_terminal({"0", {0, 2}});
        vero.add_component({"R1", "R", "10k", {{"a", "in", {2, 0}}, {"b", "out", {2, 1}}}});
        vero.add_component({"C1", "C", "47nF", {{"a", "out", {4, 1}}, {"b", "0", {4, 2}}}});

        const auto res = validate_layout(vero, rc_netlist);
        if (!res.valid) {
            std::cerr << "FAIL: Valid stripboard layout rejected!\n";
            return 1;
        }
    }

    // 2. Intentional Short Circuit (KZ): put R1.b ("out") on same uncut strip as "in" (row 0)!
    {
        Board shorted = Board::create_stripboard(10, 5);
        shorted.add_terminal({"in", {0, 0}});
        shorted.add_terminal({"out", {0, 1}});
        shorted.add_terminal({"0", {0, 2}});
        shorted.add_component({"R1", "R", "10k", {{"a", "in", {2, 0}}, {"b", "out", {5, 0}}}});
        shorted.add_component({"C1", "C", "47nF", {{"a", "out", {4, 1}}, {"b", "0", {4, 2}}}});

        const auto res = validate_layout(shorted, rc_netlist);
        if (res.valid || res.short_circuits.empty()) {
            std::cerr << "FAIL: Validator failed to catch intentional short circuit on stripboard!\n";
            return 1;
        }
    }

    // 3. Track cut fixes shared row + jumper bridges "out" back to row 1!
    {
        Board cut_fixed = Board::create_stripboard(10, 5);
        cut_fixed.add_track_cut({3, 0}); // Isolates col 0..2 ("in") from col 4..9 ("out")
        cut_fixed.add_jumper({6, 0}, {6, 1});
        cut_fixed.add_terminal({"in", {0, 0}});
        cut_fixed.add_terminal({"out", {0, 1}});
        cut_fixed.add_terminal({"0", {0, 2}});
        cut_fixed.add_component({"R1", "R", "10k", {{"a", "in", {2, 0}}, {"b", "out", {5, 0}}}});
        cut_fixed.add_component({"C1", "C", "47nF", {{"a", "out", {4, 1}}, {"b", "0", {4, 2}}}});

        const auto res = validate_layout(cut_fixed, rc_netlist);
        if (!res.valid) {
            std::cerr << "FAIL: Valid cut+jumper stripboard layout rejected!\n";
            return 1;
        }
    }

    // 4. Open circuit detection (missing jumper across a track cut)
    {
        Board open_board = Board::create_stripboard(10, 5);
        open_board.add_track_cut({3, 1}); // Splits "out" strip between R1.b (col 2) and C1.a (col 4)
        open_board.add_terminal({"in", {0, 0}});
        open_board.add_terminal({"out", {0, 1}});
        open_board.add_terminal({"0", {0, 2}});
        open_board.add_component({"R1", "R", "10k", {{"a", "in", {2, 0}}, {"b", "out", {2, 1}}}});
        open_board.add_component({"C1", "C", "47nF", {{"a", "out", {4, 1}}, {"b", "0", {4, 2}}}});

        const auto res = validate_layout(open_board, rc_netlist);
        if (res.valid || res.open_circuits.empty()) {
            std::cerr << "FAIL: Validator failed to catch open circuit!\n";
            return 1;
        }
    }

    // 5. Valid manual Breadboard layout (power rail row 1 = GND, col 5 top strip = in, col 8 top strip = out)
    {
        Board bb = Board::create_breadboard(20);
        bb.add_terminal({"in", {5, 2}});
        bb.add_terminal({"out", {8, 2}});
        bb.add_terminal({"0", {2, 1}}); // Top negative GND rail
        bb.add_component({"R1", "R", "10k", {{"a", "in", {5, 4}}, {"b", "out", {8, 4}}}});
        bb.add_component({"C1", "C", "47nF", {{"a", "out", {8, 3}}, {"b", "0", {8, 1}}}});

        const auto res = validate_layout(bb, rc_netlist);
        if (!res.valid) {
            std::cerr << "FAIL: Valid breadboard layout rejected!\n";
            return 1;
        }

        // Intentional Breadboard Short: connect col 5 ("in") to col 8 ("out") with a rogue jumper
        bb.add_jumper({5, 6}, {8, 6});
        const auto res_short = validate_layout(bb, rc_netlist);
        if (res_short.valid || res_short.short_circuits.empty()) {
            std::cerr << "FAIL: Validator failed to catch Breadboard short circuit!\n";
            return 1;
        }
    }

    // 6. Steps 4.3 & 4.4: Auto-Router on Diode Clipper & LPB-1 BJT Booster (Stripboard + Breadboard)
    {
        LayoutNetlist clipper;
        clipper.name = "Diode Clipper (6 parts)";
        clipper.external_nets = {"in", "out", "0"};
        clipper.components = {
            {"C_in", "C", "100nF", {{"a", "in"}, {"b", "n1"}}},
            {"R1", "R", "10k", {{"a", "n1"}, {"b", "n_clip"}}},
            {"D1", "Diode", "1N4148", {{"anode", "n_clip"}, {"cathode", "0"}}},
            {"D2", "Diode", "1N4148", {{"anode", "0"}, {"cathode", "n_clip"}}},
            {"C_flt", "C", "1nF", {{"a", "n_clip"}, {"b", "0"}}},
            {"VR1", "Pot", "50k", {{"cw", "n_clip"}, {"wiper", "out"}, {"ccw", "0"}}},
        };

        LayoutNetlist booster;
        booster.name = "LPB-1 BJT Booster (8 parts)";
        booster.external_nets = {"in", "out", "0", "vcc"};
        booster.components = {
            {"C_in", "C", "100nF", {{"a", "in"}, {"b", "n_base"}}},
            {"R_b1", "R", "430k", {{"a", "vcc"}, {"b", "n_base"}}},
            {"R_b2", "R", "43k", {{"a", "n_base"}, {"b", "0"}}},
            {"Q1", "BJT", "2N5088", {{"c", "n_col"}, {"b", "n_base"}, {"e", "n_em"}}},
            {"R_c", "R", "10k", {{"a", "vcc"}, {"b", "n_col"}}},
            {"R_e", "R", "390R", {{"a", "n_em"}, {"b", "0"}}},
            {"C_out", "C", "100nF", {{"a", "n_col"}, {"b", "n_lvl"}}},
            {"VR1", "Pot", "100k", {{"cw", "n_lvl"}, {"wiper", "out"}, {"ccw", "0"}}},
        };

        for (const auto* circuit : {&clipper, &booster}) {
            for (BoardType btype : {BoardType::Stripboard, BoardType::Breadboard}) {
                const auto cands = auto_route_netlist(
                    *circuit,
                    AutoRouteOptions{.board_type = btype, .max_candidates = 3, .sa_iterations = 800, .seed = 42});
                if (cands.size() < 2) {
                    std::cerr << "FAIL: Expected >= 2 layout candidates for " << circuit->name
                              << " (got " << cands.size() << ")\n";
                    return 1;
                }
                for (const auto& c : cands) {
                    if (!c.validation.valid || !c.validation.short_circuits.empty() ||
                        !c.validation.open_circuits.empty()) {
                        std::cerr << "FAIL: Auto-routed candidate '" << c.variant_label
                                  << "' failed validation for " << circuit->name << "\n";
                        return 1;
                    }
                    // Double-check independently with validate_layout()
                    const auto recheck = validate_layout(c.board, *circuit);
                    if (!recheck.valid) {
                        std::cerr << "FAIL: Independent re-validation failed for " << circuit->name << "\n";
                        return 1;
                    }
                }
                // Verify candidates are sorted best-score first
                if (cands[0].metrics.penalty_score > cands[1].metrics.penalty_score) {
                    std::cerr << "FAIL: Candidates not sorted by penalty_score\n";
                    return 1;
                }
            }
        }
    }

    // 7. .psim v2 serialization / deserialization + engineering value parser & pretty formatter
    {
        double val = 0.0;
        if (!parse_engineering_value("4.7k", val) || std::abs(val - 4700.0) > 1e-6) {
            std::cerr << "FAIL: parse_engineering_value(4.7k) failed\n";
            return 1;
        }
        if (!parse_engineering_value("4k7", val) || std::abs(val - 4700.0) > 1e-6) {
            std::cerr << "FAIL: parse_engineering_value(4k7) failed\n";
            return 1;
        }
        if (!parse_engineering_value("47n", val) || std::abs(val - 47e-9) > 1e-15) {
            std::cerr << "FAIL: parse_engineering_value(47n) failed\n";
            return 1;
        }
        if (!parse_engineering_value("100uF", val) || std::abs(val - 100e-6) > 1e-12) {
            std::cerr << "FAIL: parse_engineering_value(100uF) failed\n";
            return 1;
        }
        if (!parse_engineering_value("1M", val) || std::abs(val - 1e6) > 1e-3) {
            std::cerr << "FAIL: parse_engineering_value(1M) failed\n";
            return 1;
        }
        if (format_value_pretty("R", "4.7k") != "4.7 k\xCE\xA9") {
            std::cerr << "FAIL: format_value_pretty(R, 4.7k) got: " << format_value_pretty("R", "4.7k") << "\n";
            return 1;
        }
        if (format_value_pretty("C", "47n") != "47 nF") {
            std::cerr << "FAIL: format_value_pretty(C, 47n) got: " << format_value_pretty("C", "47n") << "\n";
            return 1;
        }
        if (format_value_pretty("C", "100u") != "100 \xC2\xB5""F") {
            std::cerr << "FAIL: format_value_pretty(C, 100u) got: " << format_value_pretty("C", "100u") << "\n";
            return 1;
        }

        // Build a .psim project with auto-routed layout, serialize, reload, and verify all 4 sections
        PsimProject proj;
        proj.meta.name = "TS Clipping Test";
        proj.meta.author = "UnitTest";
        proj.meta.date = "2026-12-21";
        proj.components = {
            PsimComponent{
                .id = "R1", .type = "R", .label = "R1", .value = "4.7k", .footprint = "AXIAL",
                .pins = {{"a", "in"}, {"b", "n1"}}},
            PsimComponent{
                .id = "C1", .type = "C", .label = "C1", .value = "47nF", .footprint = "FILM",
                .pins = {{"a", "n1"}, {"b", "0"}}},
            PsimComponent{
                .id = "VR1", .type = "Pot", .label = "Level", .value = "100k", .footprint = "POT-3",
                .pins = {{"cw", "n1"}, {"wiper", "out"}, {"ccw", "0"}},
                .pot_taper = "log", .pot_position = 0.65},
        };
        const auto ln = psim_to_layout_netlist(proj);
        const auto cands = auto_route_netlist(ln, AutoRouteOptions{.board_type = BoardType::Breadboard});
        if (cands.empty()) {
            std::cerr << "FAIL: auto_route_netlist returned empty for .psim test\n";
            return 1;
        }
        sync_board_into_psim(proj, cands[0].board);

        const std::string saved_psim = serialize_psim_json(proj);
        PsimProject loaded;
        std::string err;
        std::vector<std::string> warnings;
        if (!deserialize_psim_json(saved_psim, loaded, err, &warnings)) {
            std::cerr << "FAIL: deserialize_psim_json failed: " << err << "\n";
            return 1;
        }
        if (loaded.meta.name != "TS Clipping Test" || loaded.components.size() != 3 ||
            loaded.nets.empty() || !loaded.layout.has_layout) {
            std::cerr << "FAIL: .psim round-trip lost sections\n";
            return 1;
        }
        const auto restored_board = psim_to_board(loaded);
        if (!restored_board.has_value()) {
            std::cerr << "FAIL: psim_to_board failed after reload\n";
            return 1;
        }
        const auto val_res = validate_layout(*restored_board, psim_to_layout_netlist(loaded));
        if (!val_res.valid) {
            std::cerr << "FAIL: Restored .psim board failed electrical validation\n";
            return 1;
        }
        const std::string spice_json = psim_to_spice_json(loaded);
        if (spice_json.find("4700") == std::string::npos || spice_json.find("Level") == std::string::npos) {
            std::cerr << "FAIL: psim_to_spice_json missing expected fields\n";
            return 1;
        }
    }

    // 8. Physical net extraction from interactive board edits (wires, cuts, shorts)
    {
        Board bb = Board::create_breadboard(16);
        bb.add_terminal({"in", {2, 2}});
        bb.add_terminal({"out", {8, 2}});
        bb.add_terminal({"0", {2, 1}});
        bb.add_component({"R1", "R", "10k", {{"a", "", {2, 4}}, {"b", "", {5, 4}}}});
        bb.add_component({"C1", "C", "47nF", {{"a", "", {5, 3}}, {"b", "", {5, 1}}}});
        // Wire column 5 to column 8 (out)
        bb.add_jumper({5, 5}, {8, 5});

        const auto res = extract_physical_nets(bb);
        if (!res.valid) {
            std::cerr << "FAIL: extract_physical_nets expected valid breadboard\n";
            return 1;
        }
        const auto& r1 = bb.components()[0];
        const auto& c1 = bb.components()[1];
        if (r1.pins[0].net_name != "in" || r1.pins[1].net_name != "out" ||
            c1.pins[0].net_name != "out" || c1.pins[1].net_name != "0") {
            std::cerr << "FAIL: extract_physical_nets assigned wrong nets: R1=("
                      << r1.pins[0].net_name << "," << r1.pins[1].net_name << ") C1=("
                      << c1.pins[0].net_name << "," << c1.pins[1].net_name << ")\n";
            return 1;
        }

        // Now short 'in' to '0' with a jumper and verify short circuit detection
        bb.add_jumper({2, 6}, {4, 1});
        const auto res_short = extract_physical_nets(bb);
        if (res_short.valid || res_short.short_circuits.empty()) {
            std::cerr << "FAIL: extract_physical_nets missed terminal short circuit\n";
            return 1;
        }
    }

    // 9. Malformed & Fuzz .psim JSON deserialization resilience (corrupted user / LLM outputs)
    {
        const char* bad_psims[] = {
            "",
            "null",
            "[]",
            "{broken",
            R"({"format_version": 999})",
            R"({"format_version": 2, "meta": null, "components": "not_an_array"})",
            R"({"format_version": 2, "components": [{"id": 123, "type": [], "pins": null}]})",
            R"({"format_version": 2, "components": [{"id": "R1", "type": "R", "value": "-10k", "pins": {"a": "in", "b": "0"}}]})",
        };
        for (const char* raw : bad_psims) {
            PsimProject p;
            std::string err;
            std::vector<std::string> warns;
            (void)deserialize_psim_json(raw, p, err, &warns);
        }

        PsimProject seed_proj;
        seed_proj.meta.name = "FuzzPsim";
        seed_proj.components = {
            PsimComponent{.id = "R1", .type = "R", .label = "R1", .value = "10k", .pins = {{"a", "in"}, {"b", "out"}}},
            PsimComponent{.id = "C1", .type = "C", .label = "C1", .value = "22nF", .pins = {{"a", "out"}, {"b", "0"}}},
        };
        const std::string seed_text = serialize_psim_json(seed_proj);
        std::mt19937 rng(0x51A0F00DU);
        for (int i = 0; i < 250; ++i) {
            std::string mut = seed_text;
            const int edits = 1 + static_cast<int>(rng() % 3);
            for (int e = 0; e < edits && !mut.empty(); ++e) {
                const std::size_t pos = rng() % mut.size();
                if ((rng() & 1U) == 0U) {
                    mut[pos] = static_cast<char>(rng() & 0xFF);
                } else {
                    mut.erase(pos, std::min<std::size_t>(mut.size() - pos, 1 + (rng() % 6)));
                }
            }
            PsimProject parsed;
            std::string err;
            std::vector<std::string> warns;
            if (deserialize_psim_json(mut, parsed, err, &warns)) {
                (void)psim_to_spice_json(parsed);
            }
        }
    }

    // 10. v1.4 1:1 mm SVG Print Exporters (Stripboard Top/Mirrored, 1590B/1590BB Drill, Schematic)
    {
        PsimProject p;
        p.meta.name = "JCM800 Test Pedal";
        p.meta.author = "DIYer";
        p.meta.supply_voltage = 18.0;
        p.components = {
            PsimComponent{.id = "R1", .type = "R", .label = "R1", .value = "10k", .pins = {{"a", "in"}, {"b", "n1"}}},
            PsimComponent{.id = "C1", .type = "C", .label = "C1", .value = "47nF", .pins = {{"a", "n1"}, {"b", "0"}}},
            PsimComponent{.id = "VR1", .type = "Pot", .label = "Gain", .value = "100k", .pins = {{"cw", "n1"}, {"wiper", "out"}, {"ccw", "0"}}},
            PsimComponent{.id = "VR2", .type = "Pot", .label = "Level", .value = "100k", .pins = {{"cw", "n1"}, {"wiper", "out"}, {"ccw", "0"}}},
        };
        const auto ln = psim_to_layout_netlist(p);
        const auto cands = auto_route_netlist(ln, AutoRouteOptions{.board_type = BoardType::Stripboard});
        if (cands.empty()) {
            std::cerr << "FAIL: Stripboard route empty for SVG test\n";
            return 1;
        }
        const std::string svg_top = export_stripboard_svg(cands[0].board, ln, false);
        const std::string svg_mir = export_stripboard_svg(cands[0].board, ln, true);
        const std::string svg_1590b = export_enclosure_drill_svg(ln, EnclosureType::Hammond1590B);
        const std::string svg_1590bb = export_enclosure_drill_svg(ln, EnclosureType::Hammond1590BB);
        const std::string svg_sch = export_schematic_svg(p);

        if (svg_top.find("<svg") == std::string::npos || svg_top.find("25.4 mm") == std::string::npos ||
            svg_top.find("R1") == std::string::npos) {
            std::cerr << "FAIL: Stripboard Top SVG missing expected geometry/calibration\n";
            return 1;
        }
        if (svg_mir.find("MIRRORED COPPER SIDE") == std::string::npos || svg_mir.find("mm\"") == std::string::npos) {
            std::cerr << "FAIL: Stripboard Mirrored Copper SVG missing tag/mm units\n";
            return 1;
        }
        if (svg_1590b.find("1590B") == std::string::npos || svg_1590b.find("D=7.00mm") == std::string::npos ||
            svg_1590b.find("D=12.00mm") == std::string::npos || svg_1590b.find("50.0 mm") == std::string::npos) {
            std::cerr << "FAIL: 1590B Drill Template SVG missing expected drill markers\n";
            return 1;
        }
        if (svg_1590bb.find("1590BB") == std::string::npos || svg_1590bb.find("94.5 x 120.0 mm") == std::string::npos) {
            std::cerr << "FAIL: 1590BB Drill Template SVG missing dimensions\n";
            return 1;
        }
        if (svg_sch.find("<svg") == std::string::npos || svg_sch.find("JCM800 Test Pedal") == std::string::npos ||
            svg_sch.find("18.00V") == std::string::npos || svg_sch.find("<polyline") == std::string::npos) {
            std::cerr << "FAIL: IEEE Schematic SVG missing expected title/supply/wires\n";
            return 1;
        }
        if (svg_top.find("tonegrid-qr") == std::string::npos ||
            svg_1590b.find("tonegrid-qr") == std::string::npos) {
            std::cerr << "FAIL: Stripboard/Drill SVG missing embedded QR code\n";
            return 1;
        }
    }

    // 11. v2.0 QR Code v2, Smart BOM (E12 substitutions + Store CSVs) & Enclosure Designer
    {
        const QrMatrix qr = encode_qr_v2("tonegrid://jcm800");
        if (qr.size != 25 || !qr.get(0, 0) || !qr.get(24, 0) || !qr.get(0, 24) ||
            !qr.get(8, 17) || !qr.get(18, 18)) {
            std::cerr << "FAIL: QR v2 finder / dark-module / alignment patterns invalid\n";
            return 1;
        }

        PsimProject proj;
        proj.meta.name = "Smart BOM Test";
        proj.components.push_back(PsimComponent{
            .id = "R1", .type = "R", .value = "4.8k", .footprint = "AXIAL",
            .pins = {{"a", "in"}, {"b", "out"}}
        });
        proj.components.push_back(PsimComponent{
            .id = "C1", .type = "C", .value = "68n", .footprint = "FILM",
            .pins = {{"a", "out"}, {"b", "0"}}
        });
        std::unordered_map<std::string, SchematicPlacementHint> hints;
        hints["R1"] = SchematicPlacementHint{.gx = 0.0f, .gy = 0.0f, .rotation = 0};
        hints["C1"] = SchematicPlacementHint{.gx = 4.0f, .gy = 3.0f, .rotation = 90};
        const std::string svg_custom = export_schematic_svg(proj, &hints);
        if (svg_custom.find("transform=\"rotate(90 ") == std::string::npos) {
            std::cerr << "FAIL: export_schematic_svg did not honor layout_hints rotation\n";
            return 1;
        }
        const SmartBomReport bom = generate_smart_bom(proj);
        if (bom.total_parts != 2 || bom.estimated_total_usd <= 14.0 || bom.items.empty()) {
            std::cerr << "FAIL: generate_smart_bom returned invalid totals\n";
            return 1;
        }
        const std::string tayda = export_smart_bom_csv(bom, BomStoreFormat::TaydaCsv);
        const std::string chipdip = export_smart_bom_csv(bom, BomStoreFormat::ChipDipCsv);
        if (tayda.find("Quantity,Part Type") == std::string::npos ||
            chipdip.find("R1") == std::string::npos) {
            std::cerr << "FAIL: export_smart_bom_csv missing expected headers/parts\n";
            return 1;
        }

        EnclosureDesignConfig ecfg{};
        ecfg.box_size = PedalBoxSize::Box125B;
        ecfg.knob_style = KnobStyle::Davies1900H;
        ecfg.title = "JCM800 Mini";
        const auto clr = check_enclosure_clearance(ecfg, rc_netlist, 15, 10);
        if (!clr.fits) {
            std::cerr << "FAIL: 15x10 stripboard should fit inside 125B enclosure\n";
            return 1;
        }
        const std::string decal = export_enclosure_decal_svg(ecfg, rc_netlist);
        if (decal.find("JCM800 Mini") == std::string::npos ||
            decal.find("tonegrid-qr") == std::string::npos ||
            decal.find("50.0 mm") == std::string::npos) {
            std::cerr << "FAIL: Enclosure decal SVG missing title, QR, or 50mm ruler\n";
            return 1;
        }
    }

    std::cout << "core_layout_tests PASSED\n";
    return 0;
}
