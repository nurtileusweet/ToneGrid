#include "tonegrid/layout/enclosure_designer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "tonegrid/layout/qr_code.hpp"

namespace tonegrid::layout {

namespace {

void box_dimensions(PedalBoxSize sz, double& out_w, double& out_h, const char*& out_name) {
    switch (sz) {
    case PedalBoxSize::Box1590BB:
        out_w = 94.5;
        out_h = 120.0;
        out_name = "1590BB (94.5 x 120.0 mm)";
        break;
    case PedalBoxSize::Box125B:
        out_w = 66.5;
        out_h = 122.0;
        out_name = "125B (66.5 x 122.0 mm)";
        break;
    case PedalBoxSize::Box1590B:
    default:
        out_w = 60.5;
        out_h = 112.5;
        out_name = "1590B (60.5 x 112.5 mm)";
        break;
    }
}

double knob_diameter_mm(KnobStyle style) {
    switch (style) {
    case KnobStyle::Davies1900H: return 13.0;
    case KnobStyle::ChickenHead: return 22.0;
    case KnobStyle::MxrFluted:
    default: return 19.0;
    }
}

std::string xml_esc(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '\"': out += "&quot;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

std::string f2(double v) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

} // namespace

EnclosureClearanceReport check_enclosure_clearance(
    const EnclosureDesignConfig& cfg,
    const LayoutNetlist& netlist,
    int stripboard_cols,
    int stripboard_rows) {
    EnclosureClearanceReport rep{};
    const char* name = nullptr;
    box_dimensions(cfg.box_size, rep.enclosure_w_mm, rep.enclosure_h_mm, name);

    rep.board_w_mm = static_cast<double>(std::max(0, stripboard_cols)) * 2.54;
    rep.board_h_mm = static_cast<double>(std::max(0, stripboard_rows)) * 2.54;

    // Usable internal cavity (subtracting 4mm cast walls on each side + 32mm for footswitch/jacks)
    const double cavity_w = rep.enclosure_w_mm - 8.5;
    const double cavity_h = rep.enclosure_h_mm - 38.0;
    const bool fits_normal = (rep.board_w_mm <= cavity_w && rep.board_h_mm <= cavity_h);
    const bool fits_rotated = (rep.board_h_mm <= cavity_w && rep.board_w_mm <= cavity_h);
    if (stripboard_cols > 0 && !fits_normal && !fits_rotated) {
        rep.fits = false;
        rep.warnings.push_back(
            "Stripboard (" + f2(rep.board_w_mm) + " x " + f2(rep.board_h_mm) +
            " mm) exceeds internal cavity (" + f2(cavity_w) + " x " + f2(cavity_h) +
            " mm) — switch to 1590BB or 125B.");
    }

    std::size_t n_pots = 0;
    for (const auto& c : netlist.components) {
        if (c.type == "Pot") ++n_pots;
    }
    if (n_pots == 0) n_pots = 1;

    const std::size_t max_per_row = (cfg.box_size == PedalBoxSize::Box1590BB) ? 3 : 2;
    const std::size_t rows = (n_pots + max_per_row - 1) / max_per_row;
    const double k_diam = knob_diameter_mm(cfg.knob_style);
    const double usable_w = rep.enclosure_w_mm - 22.0;
    const double horiz_pitch = (max_per_row > 1 && n_pots > 1)
                                   ? (usable_w / static_cast<double>(std::min(max_per_row, n_pots) - 1))
                                   : usable_w;
    rep.min_knob_gap_mm = horiz_pitch - k_diam;

    if (n_pots > 1 && rep.min_knob_gap_mm < 2.5) {
        rep.fits = false;
        rep.warnings.push_back(
            "Knobs (" + f2(k_diam) + " mm) are too close (gap " + f2(rep.min_knob_gap_mm) +
            " mm) — use Davies 1900H (13 mm) or a wider enclosure.");
    }
    if (rows >= 3 && cfg.box_size == PedalBoxSize::Box1590B) {
        rep.fits = false;
        rep.warnings.push_back("3 rows of potentiometers collide with 3PDT footswitch in 1590B.");
    }
    return rep;
}

std::string export_enclosure_decal_svg(
    const EnclosureDesignConfig& cfg,
    const LayoutNetlist& netlist) {
    double enc_w = 60.5;
    double enc_h = 112.5;
    const char* enc_name = "1590B";
    box_dimensions(cfg.box_size, enc_w, enc_h, enc_name);

    std::vector<std::string> pot_labels;
    for (const auto& c : netlist.components) {
        if (c.type == "Pot") {
            pot_labels.push_back(c.value_label.empty() ? c.id : (c.id + " (" + c.value_label + ")"));
        }
    }
    if (pot_labels.empty()) pot_labels.push_back("LEVEL");

    const double margin = 14.0;
    const double total_w = enc_w + margin * 2.0 + 26.0; // Right margin for scannable QR card clear of 3PDT/pinstripe
    const double total_h = enc_h + margin * 2.0 + 14.0;
    const double ox = margin;
    const double oy = margin + 4.0;
    const double mid_x = ox + enc_w * 0.5;
    const double k_diam = knob_diameter_mm(cfg.knob_style);

    std::ostringstream s;
    s << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    s << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << f2(total_w)
      << "mm\" height=\"" << f2(total_h) << "mm\" viewBox=\"0 0 "
      << f2(total_w) << " " << f2(total_h) << "\">\n";

    // White sheet background
    s << "  <rect x=\"0\" y=\"0\" width=\"" << f2(total_w) << "\" height=\"" << f2(total_h)
      << "\" fill=\"#FFFFFF\"/>\n";
    s << "  <text x=\"" << f2(ox) << "\" y=\"7.5\" font-family=\"Arial,sans-serif\" font-size=\"3.0\" font-weight=\"bold\" fill=\"#111827\">"
      << "ToneGrid 1:1 Decal &amp; Drill Guide — " << enc_name << "</text>\n";

    // Painted Enclosure Face
    s << "  <rect x=\"" << f2(ox) << "\" y=\"" << f2(oy)
      << "\" width=\"" << f2(enc_w) << "\" height=\"" << f2(enc_h)
      << "\" rx=\"3.5\" fill=\"" << xml_esc(cfg.paint_hex)
      << "\" stroke=\"#111827\" stroke-width=\"0.4\"/>\n";
    // Decorative inner pinstripe border
    s << "  <rect x=\"" << f2(ox + 3.0) << "\" y=\"" << f2(oy + 3.0)
      << "\" width=\"" << f2(enc_w - 6.0) << "\" height=\"" << f2(enc_h - 6.0)
      << "\" rx=\"2.2\" fill=\"none\" stroke=\"" << xml_esc(cfg.accent_hex)
      << "\" stroke-width=\"0.45\" opacity=\"0.85\"/>\n";

    // Knobs + dial ticks + drill crosshairs
    const std::size_t n_pots = pot_labels.size();
    const std::size_t max_per_row = (cfg.box_size == PedalBoxSize::Box1590BB) ? 3 : 2;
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
        const double kr = k_diam * 0.5;

        // Dial graduation ticks around knob
        for (int t = 0; t <= 10; ++t) {
            const double ang = (-225.0 + 27.0 * static_cast<double>(t)) * (3.1415926535 / 180.0);
            const double r1 = kr + 1.2;
            const double r2 = kr + ((t % 5 == 0) ? 2.6 : 1.9);
            s << "  <line x1=\"" << f2(px + r1 * std::cos(ang)) << "\" y1=\"" << f2(py + r1 * std::sin(ang))
              << "\" x2=\"" << f2(px + r2 * std::cos(ang)) << "\" y2=\"" << f2(py + r2 * std::sin(ang))
              << "\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.28\"/>\n";
        }
        // Subtle knob outline + 7mm shaft drill hole + crosshair
        s << "  <circle cx=\"" << f2(px) << "\" cy=\"" << f2(py) << "\" r=\"" << f2(kr)
          << "\" fill=\"none\" stroke=\"" << xml_esc(cfg.accent_hex)
          << "\" stroke-width=\"0.25\" stroke-dasharray=\"1.2,1.2\"/>\n";
        s << "  <circle cx=\"" << f2(px) << "\" cy=\"" << f2(py)
          << "\" r=\"3.5\" fill=\"#FFFFFF\" fill-opacity=\"0.15\" stroke=\"" << xml_esc(cfg.text_hex)
          << "\" stroke-width=\"0.3\"/>\n";
        s << "  <line x1=\"" << f2(px - 2.0) << "\" y1=\"" << f2(py) << "\" x2=\"" << f2(px + 2.0) << "\" y2=\"" << f2(py)
          << "\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.2\"/>\n";
        s << "  <line x1=\"" << f2(px) << "\" y1=\"" << f2(py - 2.0) << "\" x2=\"" << f2(px) << "\" y2=\"" << f2(py + 2.0)
          << "\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.2\"/>\n";

        // Knob label
        s << "  <text x=\"" << f2(px) << "\" y=\"" << f2(py + kr + 5.2)
          << "\" text-anchor=\"middle\" font-family=\"" << xml_esc(cfg.font_family)
          << "\" font-size=\"2.7\" font-weight=\"bold\" fill=\"" << xml_esc(cfg.text_hex) << "\">"
          << xml_esc(pot_labels[i]) << "</text>\n";
    }

    // Center Title & Subtitle artwork
    const double title_y = oy + enc_h * 0.56;
    s << "  <text x=\"" << f2(mid_x) << "\" y=\"" << f2(title_y)
      << "\" text-anchor=\"middle\" font-family=\"" << xml_esc(cfg.font_family)
      << "\" font-size=\"5.2\" font-weight=\"bold\" fill=\"" << xml_esc(cfg.text_hex) << "\">"
      << xml_esc(cfg.title) << "</text>\n";
    if (!cfg.subtitle.empty()) {
        s << "  <text x=\"" << f2(mid_x) << "\" y=\"" << f2(title_y + 4.4)
          << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"2.2\" letter-spacing=\"0.6\" fill=\""
          << xml_esc(cfg.accent_hex) << "\">" << xml_esc(cfg.subtitle) << "</text>\n";
    }

    // LED + 3PDT Footswitch
    if (cfg.include_led) {
        const double ly = oy + enc_h - 38.0;
        s << "  <circle cx=\"" << f2(mid_x) << "\" cy=\"" << f2(ly)
          << "\" r=\"2.5\" fill=\"none\" stroke=\"" << xml_esc(cfg.accent_hex) << "\" stroke-width=\"0.35\"/>\n";
    }
    const double fy = oy + enc_h - 21.0;
    s << "  <circle cx=\"" << f2(mid_x) << "\" cy=\"" << f2(fy)
      << "\" r=\"6.0\" fill=\"none\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.4\"/>\n";
    s << "  <line x1=\"" << f2(mid_x - 3.0) << "\" y1=\"" << f2(fy) << "\" x2=\"" << f2(mid_x + 3.0) << "\" y2=\"" << f2(fy)
      << "\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.2\"/>\n";
    s << "  <line x1=\"" << f2(mid_x) << "\" y1=\"" << f2(fy - 3.0) << "\" x2=\"" << f2(mid_x) << "\" y2=\"" << f2(fy + 3.0)
      << "\" stroke=\"" << xml_esc(cfg.text_hex) << "\" stroke-width=\"0.2\"/>\n";

    // Optional QR Code placed cleanly in the right sheet margin (never collides with 3PDT nut or face pinstripe)
    if (cfg.include_qr) {
        const std::string payload = cfg.qr_payload.empty() ? ("tonegrid://" + cfg.title) : cfg.qr_payload;
        const QrMatrix qr = encode_qr_v2(payload);
        const double qx = ox + enc_w + 5.0;
        const double qy = oy + enc_h - 24.0;
        s << qr_to_svg_group(qr, qx, qy, 20.0, "#111827");
        s << "  <text x=\"" << f2(qx + 10.0) << "\" y=\"" << f2(qy + 23.0)
          << "\" text-anchor=\"middle\" font-family=\"monospace\" font-size=\"1.8\" fill=\"#4B5563\">Preset QR</text>\n";
    }

    // 50 mm Calibration Ruler
    const double cal_y = oy + enc_h + 9.0;
    s << "  <line x1=\"" << f2(ox) << "\" y1=\"" << f2(cal_y)
      << "\" x2=\"" << f2(ox + 50.0) << "\" y2=\"" << f2(cal_y)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <line x1=\"" << f2(ox) << "\" y1=\"" << f2(cal_y - 1.8)
      << "\" x2=\"" << f2(ox) << "\" y2=\"" << f2(cal_y + 1.8)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <line x1=\"" << f2(ox + 50.0) << "\" y1=\"" << f2(cal_y - 1.8)
      << "\" x2=\"" << f2(ox + 50.0) << "\" y2=\"" << f2(cal_y + 1.8)
      << "\" stroke=\"#111827\" stroke-width=\"0.45\"/>\n";
    s << "  <text x=\"" << f2(ox) << "\" y=\"" << f2(cal_y + 4.2)
      << "\" font-family=\"Arial,sans-serif\" font-size=\"2.2\" fill=\"#374151\">Calibration: 50.0 mm (Print at 100% scale)</text>\n";

    s << "</svg>\n";
    return s.str();
}

} // namespace tonegrid::layout
