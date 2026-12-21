#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

#include "tonegrid/dsp/spice/netlist.hpp"

namespace {

bool approx_rel(double a, double b, double rel_tol = 1.0e-9) {
    return std::fabs(a - b) <= rel_tol * std::max(1.0, std::fabs(b));
}

} // namespace

int main() {
    using namespace tonegrid::dsp::spice;

    // 1. Engineering value parser checks
    {
        double val = 0.0;
        if (!parse_engineering_value("10k", val) || !approx_rel(val, 10000.0)) {
            std::cerr << "FAIL: parse '10k'\n";
            return 1;
        }
        if (!parse_engineering_value("4k7", val) || !approx_rel(val, 4700.0)) {
            std::cerr << "FAIL: parse '4k7'\n";
            return 1;
        }
        if (!parse_engineering_value("47nF", val) || !approx_rel(val, 47.0e-9)) {
            std::cerr << "FAIL: parse '47nF'\n";
            return 1;
        }
        if (!parse_engineering_value("100p", val) || !approx_rel(val, 100.0e-12)) {
            std::cerr << "FAIL: parse '100p'\n";
            return 1;
        }
        if (!parse_engineering_value("2.2M", val) || !approx_rel(val, 2.2e6)) {
            std::cerr << "FAIL: parse '2.2M'\n";
            return 1;
        }
        if (!parse_engineering_value("470R", val) || !approx_rel(val, 470.0)) {
            std::cerr << "FAIL: parse '470R'\n";
            return 1;
        }
        if (parse_engineering_value("abc", val) || parse_engineering_value("", val)) {
            std::cerr << "FAIL: invalid engineering strings should fail\n";
            return 1;
        }
    }

    // 2. Parse sample file from disk with all 5 component types (R, C, Pot, Diode, OpAmp)
    {
        const std::filesystem::path sample_path(TONEGRID_CIRCUITS_DIR "/rc_clipper.json");
        CircuitNetlist net;
        std::string err;
        if (!parse_netlist_file(sample_path, net, err)) {
            std::cerr << "FAIL: Could not parse rc_clipper.json: " << err << "\n";
            return 1;
        }

        if (net.name != "RC Tone & Diode Clipper" || net.components.size() != 7) {
            std::cerr << "FAIL: Unexpected metadata or component count\n";
            return 1;
        }

        // Ground must always be node 0 ("0")
        if (net.nodes.empty() || net.nodes[0].id != kGroundNodeId || net.nodes[0].name != "0") {
            std::cerr << "FAIL: Ground node is not canonical node 0\n";
            return 1;
        }

        // Distinct non-ground nodes: in, out, n_fb, n_amp, n_clip => 5 non-ground nodes (6 total)
        if (net.non_ground_node_count() != 5 || net.nodes.size() != 6) {
            std::cerr << "FAIL: Expected 5 non-ground nodes, got " << net.non_ground_node_count() << "\n";
            return 1;
        }

        const auto in_id = net.find_node("in");
        const auto out_id = net.find_node("out");
        const auto clip_id = net.find_node("n_clip");
        if (!in_id || !out_id || !clip_id ||
            *in_id != net.input_node || *out_id != net.output_node) {
            std::cerr << "FAIL: Node lookup or input/output node mismatch\n";
            return 1;
        }

        // Verify incidence graph: n_clip connects R2(b), D1(anode), D2(cathode), C1(a), VR1(cw) => 5 connections
        if (net.nodes[*clip_id].connections.size() != 5) {
            std::cerr << "FAIL: Expected 5 connections on n_clip, got "
                      << net.nodes[*clip_id].connections.size() << "\n";
            return 1;
        }
        // Ground connects D1(cathode), D2(anode), C1(b), VR1(ccw) => 4 connections
        if (net.nodes[kGroundNodeId].connections.size() != 4) {
            std::cerr << "FAIL: Expected 4 connections on ground, got "
                      << net.nodes[kGroundNodeId].connections.size() << "\n";
            return 1;
        }

        const Component* r1 = net.find_component("R1");
        const Component* c1 = net.find_component("C1");
        const Component* vr1 = net.find_component("VR1");
        const Component* d1 = net.find_component("D1");
        const Component* d2 = net.find_component("D2");
        const Component* u1 = net.find_component("U1");
        if (!r1 || !c1 || !vr1 || !d1 || !d2 || !u1) {
            std::cerr << "FAIL: Missing parsed component\n";
            return 1;
        }

        if (!approx_rel(r1->value, 4700.0) || !approx_rel(c1->value, 47.0e-9) ||
            !approx_rel(vr1->value, 100000.0) || vr1->pot.taper != PotTaper::Logarithmic ||
            vr1->pot.label != "Level" || !approx_rel(vr1->pot.position, 0.7)) {
            std::cerr << "FAIL: Component values or Pot params mismatch\n";
            return 1;
        }
        if (d1->diode.model != "1N4148" || d2->diode.model != "LED" ||
            d2->diode.saturation_current >= d1->diode.saturation_current) {
            std::cerr << "FAIL: Diode model preset mismatch\n";
            return 1;
        }
        if (u1->opamp.model != "TL072" || u1->pin_node("out") != net.find_node("n_amp")) {
            std::cerr << "FAIL: OpAmp parsing mismatch\n";
            return 1;
        }
        if (net.potentiometer_indices().size() != 1) {
            std::cerr << "FAIL: Expected 1 potentiometer\n";
            return 1;
        }
    }

    // 3. Positional pin array shorthand + "GND" alias -> node 0
    {
        const char* divider_json = R"({
            "name": "Voltage Divider",
            "input_node": "in",
            "output_node": "out",
            "components": [
                { "id": "R1", "type": "R", "value": 10000, "pins": ["in", "out"] },
                { "id": "R2", "type": "R", "value": 10000, "pins": ["out", "GND"] }
            ]
        })";

        CircuitNetlist net;
        std::string err;
        if (!parse_netlist_json(divider_json, net, err)) {
            std::cerr << "FAIL: Positional divider JSON failed: " << err << "\n";
            return 1;
        }
        if (net.non_ground_node_count() != 2) {
            std::cerr << "FAIL: Expected 2 non-ground nodes for divider\n";
            return 1;
        }
        const Component* r2 = net.find_component("R2");
        if (!r2 || r2->pin_node("b") != kGroundNodeId) {
            std::cerr << "FAIL: GND alias did not normalize to node 0\n";
            return 1;
        }
    }

    // 4. Error handling on invalid netlists
    {
        const char* bad_cases[] = {
            // Broken JSON
            R"({ "name": "broken")",
            // Duplicate component ID
            R"({ "input_node": "in", "output_node": "out", "components": [
                { "id": "R1", "type": "R", "value": 1000, "pins": ["in", "out"] },
                { "id": "R1", "type": "R", "value": 1000, "pins": ["out", "0"] }
            ]})",
            // Negative resistor value
            R"({ "input_node": "in", "output_node": "out", "components": [
                { "id": "R1", "type": "R", "value": -100, "pins": ["in", "out"] },
                { "id": "R2", "type": "R", "value": 100, "pins": ["out", "0"] }
            ]})",
            // Missing Pot wiper pin
            R"({ "input_node": "in", "output_node": "out", "components": [
                { "id": "VR1", "type": "Pot", "value": "10k", "pins": { "cw": "in", "ccw": "0" } }
            ]})",
            // No ground connection
            R"({ "input_node": "in", "output_node": "out", "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["in", "out"] }
            ]})",
            // Unknown component type
            R"({ "input_node": "in", "output_node": "out", "components": [
                { "id": "X1", "type": "FluxCapacitor", "value": 1, "pins": ["in", "0"] }
            ]})",
            // Ground as input_node
            R"({ "input_node": "0", "output_node": "out", "components": [
                { "id": "R1", "type": "R", "value": "10k", "pins": ["0", "out"] }
            ]})",
        };

        for (std::size_t i = 0; i < std::size(bad_cases); ++i) {
            CircuitNetlist net;
            std::string err;
            if (parse_netlist_json(bad_cases[i], net, err) || err.empty()) {
                std::cerr << "FAIL: Bad netlist case " << i << " unexpectedly succeeded\n";
                return 1;
            }
        }
    }

    std::cout << "spice_netlist_tests PASSED\n";
    return 0;
}
