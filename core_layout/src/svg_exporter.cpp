#include "tonegrid/layout/svg_exporter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <vector>

namespace tonegrid::layout {

namespace {

std::string xml_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '\"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

std::string fmt2(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

} // namespace

std::string export_stripboard_svg(
    const Board& board,
    const LayoutNetlist& netlist,
    bool mirrored_copper_side) {
    constexpr double kPitch = 2.54; // Exact 0.1 inch Vero pitch in mm
    const int cols = std::max(1, board.dimensions().columns);
    const int rows = std::max(1, board.dimensions().rows);

    const double board_w = cols * kPitch;
    const double board_h = rows * kPitch;
    const double margin_x = 14.0;
    const double margin_top = 18.0;
    const double margin_bottom = 18.0;
    const double total_w = std::max(75.0, board_w + margin_x * 2.0);
    const double total_h = board_h + margin_top + margin_bottom;

    auto hole_x = [&](int col) -> double {
        const int eff_col = mirrored_copper_side ? (cols - 1 - col) : col;
        return margin_x + (static_cast<double>(eff_col) + 0.5) * kPitch;
    };
    auto hole_y = [&](int row) -> double {
        return margin_top + (static_cast<double>(row) + 0.5) * kPitch;
    };

    std::ostringstream s;
    s << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    s << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << fmt2(total_w)
      << "mm\" height=\"" << fmt2(total_h) << "mm\" viewBox=\"0 0 "
      << fmt2(total_w) << " " << fmt2(total_h) << "\">\n";

    // White print-friendly background
    s << "  <rect x=\"0\" y=\"0\" width=\"" << fmt2(total_w) << "\" height=\"" << fmt2(total_h)
      << "\" fill=\"#FFFFFF\"/>\n";

    // Header title block
    const std::string title = netlist.name.empty() ? "ToneGrid Stripboard" : netlist.name;
    const std::string view_tag = mirrored_copper_side
                                     ? "MIRRORED COPPER SIDE (TRACK CUT GUIDE - PRINT 1:1)"
                                     : "COMPONENT SIDE (TOP VIEW - PRINT 1:1)";
    s << "  <text x=\"" << fmt2(margin_x) << "\" y=\"6.5\" font-family=\"Arial,sans-serif\" font-size=\"3.8\" font-weight=\"bold\" fill=\"#111827\">"
      << xml_escape(title) << "</text>\n";
    s << "  <text x=\"" << fmt2(margin_x) << "\" y=\"11.0\" font-family=\"Arial,sans-serif\" font-size=\"2.4\" fill=\"#4B5563\">"
      << view_tag << " | " << cols << "x" << rows << " holes ("
      << fmt2(board_w) << " x " << fmt2(board_h) << " mm) | "
      << board.track_cuts().size() << " cuts, " << board.jumpers().size() << " links</text>\n";

    // Board substrate rectangle
    const char* bg_fill = mirrored_copper_side ? "#FDE68A" : "#FEF3C7";
    s << "  <rect x=\"" << fmt2(margin_x) << "\" y=\"" << fmt2(margin_top)
      << "\" width=\"" << fmt2(board_w) << "\" height=\"" << fmt2(board_h)
      << "\" rx=\"1.0\" fill=\"" << bg_fill << "\" stroke=\"#92400E\" stroke-width=\"0.4\"/>\n";

    // Horizontal copper strips
    const char* strip_col = mirrored_copper_side ? "#D97706" : "#E5C07B";
    const double strip_h = mirrored_copper_side ? 1.85 : 1.35;
    for (int r = 0; r < rows; ++r) {
        const double cy = hole_y(r);
        s << "  <rect x=\"" << fmt2(margin_x + 0.4) << "\" y=\"" << fmt2(cy - strip_h * 0.5)
          << "\" width=\"" << fmt2(board_w - 0.8) << "\" height=\"" << fmt2(strip_h)
          << "\" fill=\"" << strip_col << "\" opacity=\"" << (mirrored_copper_side ? "0.75" : "0.45") << "\"/>\n";
        // Row number label along left edge
        s << "  <text x=\"" << fmt2(margin_x - 2.0) << "\" y=\"" << fmt2(cy + 0.7)
          << "\" text-anchor=\"end\" font-family=\"monospace\" font-size=\"1.6\" fill=\"#6B7280\">"
          << (r + 1) << "</text>\n";
    }

    // Column numbers along top edge
    for (int c = 0; c < cols; ++c) {
        if ((c % 2) == 0 || c == cols - 1) {
            const double cx = hole_x(c);
            s << "  <text x=\"" << fmt2(cx) << "\" y=\"" << fmt2(margin_top - 1.5)
              << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"1.5\" fill=\"#6B7280\">"
              << (c + 1) << "</text>\n";
        }
    }

    // Grid holes
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            s << "  <circle cx=\"" << fmt2(hole_x(c)) << "\" cy=\"" << fmt2(hole_y(r))
              << "\" r=\"0.48\" fill=\"#FFFFFF\" stroke=\"#78350F\" stroke-width=\"0.18\"/>\n";
        }
    }

    // Track cuts (red circles + crisp X on both views, extra prominent on copper side!)
    for (const auto& cut : board.track_cuts()) {
        const double cx = hole_x(cut.col);
        const double cy = hole_y(cut.row);
        s << "  <circle cx=\"" << fmt2(cx) << "\" cy=\"" << fmt2(cy)
          << "\" r=\"1.05\" fill=\"#FEE2E2\" stroke=\"#DC2626\" stroke-width=\"0.35\"/>\n";
        s << "  <line x1=\"" << fmt2(cx - 0.7) << "\" y1=\"" << fmt2(cy - 0.7)
          << "\" x2=\"" << fmt2(cx + 0.7) << "\" y2=\"" << fmt2(cy + 0.7)
          << "\" stroke=\"#DC2626\" stroke-width=\"0.38\"/>\n";
        s << "  <line x1=\"" << fmt2(cx + 0.7) << "\" y1=\"" << fmt2(cy - 0.7)
          << "\" x2=\"" << fmt2(cx - 0.7) << "\" y2=\"" << fmt2(cy + 0.7)
          << "\" stroke=\"#DC2626\" stroke-width=\"0.38\"/>\n";
    }

    if (!mirrored_copper_side) {
        // Wire jumpers (blue insulated links)
        for (const auto& j : board.jumpers()) {
            const double x1 = hole_x(j.a.col);
            const double y1 = hole_y(j.a.row);
            const double x2 = hole_x(j.b.col);
            const double y2 = hole_y(j.b.row);
            s << "  <line x1=\"" << fmt2(x1) << "\" y1=\"" << fmt2(y1)
              << "\" x2=\"" << fmt2(x2) << "\" y2=\"" << fmt2(y2)
              << "\" stroke=\"#2563EB\" stroke-width=\"0.65\" stroke-linecap=\"round\"/>\n";
        }

        // Components
        for (const auto& comp : board.components()) {
            if (comp.pins.empty()) continue;
            double min_x = hole_x(comp.pins[0].pos.col);
            double max_x = min_x;
            double min_y = hole_y(comp.pins[0].pos.row);
            double max_y = min_y;
            for (const auto& p : comp.pins) {
                const double px = hole_x(p.pos.col);
                const double py = hole_y(p.pos.row);
                min_x = std::min(min_x, px);
                max_x = std::max(max_x, px);
                min_y = std::min(min_y, py);
                max_y = std::max(max_y, py);
            }
            const double cx = 0.5 * (min_x + max_x);
            const double cy = 0.5 * (min_y + max_y);

            if ((comp.type == "OpAmp" || comp.type == "IC") && comp.pins.size() >= 4) {
                // DIP-8 IC body
                const double bx = min_x + 0.6;
                const double bw = std::max(3.6, (max_x - min_x) - 1.2);
                const double by = min_y - 0.8;
                const double bh = std::max(4.0, (max_y - min_y) + 1.6);
                s << "  <rect x=\"" << fmt2(bx) << "\" y=\"" << fmt2(by)
                  << "\" width=\"" << fmt2(bw) << "\" height=\"" << fmt2(bh)
                  << "\" rx=\"0.5\" fill=\"#1F2937\" stroke=\"#000000\" stroke-width=\"0.28\"/>\n";
                s << "  <circle cx=\"" << fmt2(bx + 1.0) << "\" cy=\"" << fmt2(by + 1.2)
                  << "\" r=\"0.4\" fill=\"#9CA3AF\"/>\n";
                s << "  <text x=\"" << fmt2(cx) << "\" y=\"" << fmt2(cy + 0.7)
                  << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"1.7\" font-weight=\"bold\" fill=\"#F9FAFB\">"
                  << xml_escape(comp.id) << "</text>\n";
            } else {
                // Leads from each pin to body center
                for (const auto& p : comp.pins) {
                    s << "  <line x1=\"" << fmt2(hole_x(p.pos.col)) << "\" y1=\"" << fmt2(hole_y(p.pos.row))
                      << "\" x2=\"" << fmt2(cx) << "\" y2=\"" << fmt2(cy)
                      << "\" stroke=\"#4B5563\" stroke-width=\"0.42\"/>\n";
                }
                const char* body_col = "#D97706";
                if (comp.type == "C") body_col = "#DC2626";
                else if (comp.type == "Diode") body_col = "#111827";
                else if (comp.type == "Pot") body_col = "#0284C7";
                else if (comp.type == "BJT" || comp.type == "JFET") body_col = "#374151";
                else if (comp.type == "Triode") body_col = "#B45309";

                s << "  <rect x=\"" << fmt2(cx - 1.35) << "\" y=\"" << fmt2(cy - 1.05)
                  << "\" width=\"2.70\" height=\"2.10\" rx=\"0.4\" fill=\"" << body_col
                  << "\" stroke=\"#111827\" stroke-width=\"0.22\"/>\n";
                s << "  <text x=\"" << fmt2(cx) << "\" y=\"" << fmt2(cy + 0.55)
                  << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"1.35\" font-weight=\"bold\" fill=\"#FFFFFF\">"
                  << xml_escape(comp.id) << "</text>\n";
            }
        }

        // External terminals (IN, OUT, GND, VCC)
        for (const auto& t : board.terminals()) {
            const double tx = hole_x(t.pos.col);
            const double ty = hole_y(t.pos.row);
            const char* tcol = "#16A34A";
            if (t.net_name == "out") tcol = "#EA580C";
            else if (t.net_name == "0" || t.net_name == "GND") tcol = "#2563EB";
            else if (t.net_name == "vcc" || t.net_name == "VCC") tcol = "#DC2626";
            s << "  <circle cx=\"" << fmt2(tx) << "\" cy=\"" << fmt2(ty)
              << "\" r=\"0.95\" fill=\"" << tcol << "\" stroke=\"#111827\" stroke-width=\"0.25\"/>\n";
            s << "  <text x=\"" << fmt2(tx) << "\" y=\"" << fmt2(ty - 1.3)
              << "\" text-anchor=\"middle\" font-family=\"Arial,sans-serif\" font-size=\"1.7\" font-weight=\"bold\" fill=\""
              << tcol << "\">" << xml_escape(t.net_name == "0" ? "GND" : t.net_name) << "</text>\n";
        }
    }

    // 25.4 mm (1.0 inch) print calibration ruler at bottom
    const double ruler_y = margin_top + board_h + 8.5;
    s << "  <line x1=\"" << fmt2(margin_x) << "\" y1=\"" << fmt2(ruler_y)
      << "\" x2=\"" << fmt2(margin_x + 25.4) << "\" y2=\"" << fmt2(ruler_y)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <line x1=\"" << fmt2(margin_x) << "\" y1=\"" << fmt2(ruler_y - 1.5)
      << "\" x2=\"" << fmt2(margin_x) << "\" y2=\"" << fmt2(ruler_y + 1.5)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <line x1=\"" << fmt2(margin_x + 25.4) << "\" y1=\"" << fmt2(ruler_y - 1.5)
      << "\" x2=\"" << fmt2(margin_x + 25.4) << "\" y2=\"" << fmt2(ruler_y + 1.5)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <text x=\"" << fmt2(margin_x + 27.5) << "\" y=\"" << fmt2(ruler_y + 0.8)
      << "\" font-family=\"Arial,sans-serif\" font-size=\"2.2\" fill=\"#111827\">Calibration: 25.4 mm (1.0 in / 10 holes)</text>\n";

    s << "</svg>\n";
    return s.str();
}

std::string export_enclosure_drill_svg(
    const LayoutNetlist& netlist,
    EnclosureType enclosure) {
    const bool is_bb = (enclosure == EnclosureType::Hammond1590BB);
    const double enc_w = is_bb ? 94.5 : 60.5;
    const double enc_h = is_bb ? 120.0 : 112.5;
    const char* enc_name = is_bb ? "1590BB (94.5 x 120.0 mm)" : "1590B (60.5 x 112.5 mm)";

    // Collect potentiometers from netlist
    std::vector<std::string> pot_labels;
    for (const auto& c : netlist.components) {
        if (c.type == "Pot") {
            pot_labels.push_back(c.id + " (" + c.value_label + ")");
        }
    }
    if (pot_labels.empty()) {
        pot_labels.push_back("Level");
    }

    const double margin = 16.0;
    const double total_w = enc_w + margin * 2.0 + 36.0; // Extra right margin for side-wall jack callouts
    const double total_h = enc_h + margin * 2.0 + 18.0;
    const double ox = margin;
    const double oy = margin + 8.0;

    std::ostringstream s;
    s << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    s << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << fmt2(total_w)
      << "mm\" height=\"" << fmt2(total_h) << "mm\" viewBox=\"0 0 "
      << fmt2(total_w) << " " << fmt2(total_h) << "\">\n";

    s << "  <rect x=\"0\" y=\"0\" width=\"" << fmt2(total_w) << "\" height=\"" << fmt2(total_h)
      << "\" fill=\"#FFFFFF\"/>\n";

    // Title
    const std::string title = netlist.name.empty() ? "ToneGrid Pedal" : netlist.name;
    s << "  <text x=\"" << fmt2(ox) << "\" y=\"7.0\" font-family=\"Arial,sans-serif\" font-size=\"4.0\" font-weight=\"bold\" fill=\"#111827\">"
      << xml_escape(title) << " - Drill Template (1:1)</text>\n";
    s << "  <text x=\"" << fmt2(ox) << "\" y=\"11.8\" font-family=\"Arial,sans-serif\" font-size=\"2.6\" fill=\"#4B5563\">"
      << "Enclosure: " << enc_name << " | Print at 100% scale (no fit-to-page)</text>\n";

    // Outer enclosure perimeter + inner wall clearance (4.0 mm)
    s << "  <rect x=\"" << fmt2(ox) << "\" y=\"" << fmt2(oy)
      << "\" width=\"" << fmt2(enc_w) << "\" height=\"" << fmt2(enc_h)
      << "\" rx=\"3.5\" fill=\"#F9FAFB\" stroke=\"#111827\" stroke-width=\"0.5\"/>\n";
    s << "  <rect x=\"" << fmt2(ox + 4.0) << "\" y=\"" << fmt2(oy + 4.0)
      << "\" width=\"" << fmt2(enc_w - 8.0) << "\" height=\"" << fmt2(enc_h - 8.0)
      << "\" rx=\"2.0\" fill=\"none\" stroke=\"#9CA3AF\" stroke-width=\"0.25\" stroke-dasharray=\"2,1.5\"/>\n";

    // Center vertical alignment guide
    const double mid_x = ox + enc_w * 0.5;
    s << "  <line x1=\"" << fmt2(mid_x) << "\" y1=\"" << fmt2(oy + 2.0)
      << "\" x2=\"" << fmt2(mid_x) << "\" y2=\"" << fmt2(oy + enc_h - 2.0)
      << "\" stroke=\"#D1D5DB\" stroke-width=\"0.2\" stroke-dasharray=\"1.5,1.5\"/>\n";

    auto draw_drill_hole = [&](double cx, double cy, double diam_mm, const std::string& label, const char* col) {
        const double r = diam_mm * 0.5;
        s << "  <circle cx=\"" << fmt2(cx) << "\" cy=\"" << fmt2(cy)
          << "\" r=\"" << fmt2(r) << "\" fill=\"none\" stroke=\"" << col << "\" stroke-width=\"0.4\"/>\n";
        // Crosshair
        s << "  <line x1=\"" << fmt2(cx - r - 2.0) << "\" y1=\"" << fmt2(cy)
          << "\" x2=\"" << fmt2(cx + r + 2.0) << "\" y2=\"" << fmt2(cy)
          << "\" stroke=\"" << col << "\" stroke-width=\"0.2\"/>\n";
        s << "  <line x1=\"" << fmt2(cx) << "\" y1=\"" << fmt2(cy - r - 2.0)
          << "\" x2=\"" << fmt2(cx) << "\" y2=\"" << fmt2(cy + r + 2.0)
          << "\" stroke=\"" << col << "\" stroke-width=\"0.2\"/>\n";
        s << "  <text x=\"" << fmt2(cx) << "\" y=\"" << fmt2(cy + r + 3.2)
          << "\" text-anchor=\"middle\" font-family=\"Arial,sans-serif\" font-size=\"2.2\" font-weight=\"bold\" fill=\"#111827\">"
          << xml_escape(label) << "</text>\n";
        s << "  <text x=\"" << fmt2(cx) << "\" y=\"" << fmt2(cy + r + 5.6)
          << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"1.8\" fill=\"#4B5563\">"
          << "D=" << fmt2(diam_mm) << "mm</text>\n";
    };

    // Lay out potentiometers cleanly in 1 or 2 rows across upper face (Alpha 16mm pot = 7.0 mm shaft hole)
    const std::size_t n_pots = pot_labels.size();
    const std::size_t max_per_row = is_bb ? 3 : 2;
    const std::size_t num_rows = (n_pots + max_per_row - 1) / max_per_row;
    const double usable_w = enc_w - 22.0;
    const double row_spacing = (num_rows >= 3) ? 21.0 : 25.0;
    const double first_row_y = oy + 19.0;

    for (std::size_t i = 0; i < n_pots; ++i) {
        const std::size_t r = i / max_per_row;
        const std::size_t cols_in_row = std::min(max_per_row, n_pots - r * max_per_row);
        const std::size_t c = i % max_per_row;
        const double px = (cols_in_row == 1)
                              ? mid_x
                              : (ox + 11.0 + usable_w * (static_cast<double>(c) / static_cast<double>(cols_in_row - 1)));
        const double py = first_row_y + static_cast<double>(r) * row_spacing;
        draw_drill_hole(px, py, 7.0, pot_labels[i], "#2563EB");
    }

    // 3PDT Footswitch (12.0 mm) + optional LED (5.0 mm)
    draw_drill_hole(mid_x, oy + enc_h - 22.0, 12.0, "3PDT Footswitch", "#DC2626");
    draw_drill_hole(mid_x, oy + enc_h - 39.0, 5.0, "LED (Optional)", "#16A34A");

    // Side-wall & top-wall jack annotations
    const double rx = ox + enc_w + 4.0;
    s << "  <text x=\"" << fmt2(rx) << "\" y=\"" << fmt2(oy + 12.0)
      << "\" font-family=\"Arial,sans-serif\" font-size=\"2.6\" font-weight=\"bold\" fill=\"#111827\">Side / Top Jacks:</text>\n";
    s << "  <text x=\"" << fmt2(rx) << "\" y=\"" << fmt2(oy + 17.5)
      << "\" font-family=\"monospace\" font-size=\"2.1\" fill=\"#374151\">- Input 1/4\": D=9.5mm</text>\n";
    s << "  <text x=\"" << fmt2(rx) << "\" y=\"" << fmt2(oy + 22.0)
      << "\" font-family=\"monospace\" font-size=\"2.1\" fill=\"#374151\">- Output 1/4\": D=9.5mm</text>\n";
    s << "  <text x=\"" << fmt2(rx) << "\" y=\"" << fmt2(oy + 26.5)
      << "\" font-family=\"monospace\" font-size=\"2.1\" fill=\"#374151\">- DC 2.1mm: D=12.5mm</text>\n";
    s << "  <text x=\"" << fmt2(rx) << "\" y=\"" << fmt2(oy + 31.0)
      << "\" font-family=\"monospace\" font-size=\"2.1\" fill=\"#374151\">- Toggle SW: D=6.5mm</text>\n";

    // 50.0 mm calibration ruler at bottom
    const double cal_y = oy + enc_h + 11.0;
    s << "  <line x1=\"" << fmt2(ox) << "\" y1=\"" << fmt2(cal_y)
      << "\" x2=\"" << fmt2(ox + 50.0) << "\" y2=\"" << fmt2(cal_y)
      << "\" stroke=\"#111827\" stroke-width=\"0.5\"/>\n";
    s << "  <line x1=\"" << fmt2(ox) << "\" y1=\"" << fmt2(cal_y - 2.0)
      << "\" x2=\"" << fmt2(ox) << "\" y2=\"" << fmt2(cal_y + 2.0)
      << "\" stroke=\"#111827\" stroke-width=\"0.5\"/>\n";
    s << "  <line x1=\"" << fmt2(ox + 50.0) << "\" y1=\"" << fmt2(cal_y - 2.0)
      << "\" x2=\"" << fmt2(ox + 50.0) << "\" y2=\"" << fmt2(cal_y + 2.0)
      << "\" stroke=\"#111827\" stroke-width=\"0.5\"/>\n";
    s << "  <text x=\"" << fmt2(ox + 52.5) << "\" y=\"" << fmt2(cal_y + 0.9)
      << "\" font-family=\"Arial,sans-serif\" font-size=\"2.5\" fill=\"#111827\">Verify 50.0 mm with ruler before drilling</text>\n";

    s << "</svg>\n";
    return s.str();
}

std::string export_schematic_svg(const PsimProject& project) {
    const std::size_t n = project.components.size();
    const std::size_t cols = std::max<std::size_t>(1, std::min<std::size_t>(5, n));
    const std::size_t rows = std::max<std::size_t>(1, (n + cols - 1) / cols);

    const double cell_w = 190.0;
    const double cell_h = 105.0;
    const double pad_x = 30.0;
    const double header_h = 56.0;
    const double total_w = std::max(540.0, pad_x * 2.0 + static_cast<double>(cols) * cell_w);
    const double total_h = header_h + static_cast<double>(rows) * cell_h + 36.0;

    std::ostringstream s;
    s << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    s << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << fmt2(total_w)
      << "px\" height=\"" << fmt2(total_h) << "px\" viewBox=\"0 0 "
      << fmt2(total_w) << " " << fmt2(total_h) << "\">\n";

    // Subtle engineering graph-paper background
    s << "  <rect x=\"0\" y=\"0\" width=\"" << fmt2(total_w) << "\" height=\"" << fmt2(total_h)
      << "\" fill=\"#FAF8F2\"/>\n";
    for (double x = 20.0; x < total_w; x += 20.0) {
        s << "  <line x1=\"" << fmt2(x) << "\" y1=\"0\" x2=\"" << fmt2(x) << "\" y2=\"" << fmt2(total_h)
          << "\" stroke=\"#E5E7EB\" stroke-width=\"0.6\"/>\n";
    }
    for (double y = 20.0; y < total_h; y += 20.0) {
        s << "  <line x1=\"0\" y1=\"" << fmt2(y) << "\" x2=\"" << fmt2(total_w) << "\" y2=\"" << fmt2(y)
          << "\" stroke=\"#E5E7EB\" stroke-width=\"0.6\"/>\n";
    }

    // Header
    const std::string title = project.meta.name.empty() ? "ToneGrid Schematic" : project.meta.name;
    s << "  <text x=\"24\" y=\"28\" font-family=\"Arial,sans-serif\" font-size=\"18\" font-weight=\"bold\" fill=\"#111827\">"
      << xml_escape(title) << "</text>\n";
    s << "  <text x=\"24\" y=\"46\" font-family=\"monospace\" font-size=\"11\" fill=\"#4B5563\">"
      << "Supply: " << fmt2(project.meta.supply_voltage) << "V | Parts: " << n
      << " | Input: " << xml_escape(project.meta.input_net)
      << " | Output: " << xml_escape(project.meta.output_net)
      << " | Author: " << xml_escape(project.meta.author) << "</text>\n";

    for (std::size_t i = 0; i < n; ++i) {
        const auto& c = project.components[i];
        const std::size_t r = i / cols;
        const std::size_t col = i % cols;
        const double x0 = pad_x + static_cast<double>(col) * cell_w;
        const double y0 = header_h + static_cast<double>(r) * cell_h;

        s << "  <rect x=\"" << fmt2(x0) << "\" y=\"" << fmt2(y0)
          << "\" width=\"" << fmt2(cell_w - 18.0) << "\" height=\"" << fmt2(cell_h - 14.0)
          << "\" rx=\"6\" fill=\"#FFFFFF\" stroke=\"#374151\" stroke-width=\"1.2\"/>\n";
        s << "  <text x=\"" << fmt2(x0 + 10.0) << "\" y=\"" << fmt2(y0 + 19.0)
          << "\" font-family=\"Arial,sans-serif\" font-size=\"12\" font-weight=\"bold\" fill=\"#111827\">"
          << xml_escape(c.id + " (" + c.type + ")") << "</text>\n";
        const std::string val_pretty = format_value_pretty(c.type, c.value.empty() ? c.model : c.value);
        s << "  <text x=\"" << fmt2(x0 + 10.0) << "\" y=\"" << fmt2(y0 + 35.0)
          << "\" font-family=\"monospace\" font-size=\"11\" fill=\"#4F46E5\">"
          << xml_escape(val_pretty) << "</text>\n";

        // Pin -> Net table inside symbol card (up to 4 lines, compact)
        std::ostringstream pins_str;
        for (std::size_t p = 0; p < c.pins.size(); ++p) {
            if (p > 0) pins_str << "  ";
            pins_str << c.pins[p].pin_name << ":" << (c.pins[p].net_name == "0" ? "GND" : c.pins[p].net_name);
        }
        const std::string ptxt = pins_str.str();
        const std::string line1 = ptxt.substr(0, 26);
        const std::string line2 = (ptxt.size() > 26) ? ptxt.substr(26, 26) : "";
        s << "  <text x=\"" << fmt2(x0 + 10.0) << "\" y=\"" << fmt2(y0 + 56.0)
          << "\" font-family=\"monospace\" font-size=\"9.5\" fill=\"#374151\">"
          << xml_escape(line1) << "</text>\n";
        if (!line2.empty()) {
            s << "  <text x=\"" << fmt2(x0 + 10.0) << "\" y=\"" << fmt2(y0 + 70.0)
              << "\" font-family=\"monospace\" font-size=\"9.5\" fill=\"#374151\">"
              << xml_escape(line2) << "</text>\n";
        }
    }

    s << "</svg>\n";
    return s.str();
}

} // namespace tonegrid::layout
