// labplot_writer.h  — single-header LabPlot (.lml) project writer
// ---------------------------------------------------------------------------
// Generates LabPlot project files containing a 2D cartesian plot. Supports:
//   * per-curve plot type: Dots, Line, DotsAndLine, Bezier (cubic spline)
//   * any number of curves, each with its own colour (auto-palette if unset)
//   * an optional legend (curve names)
//   * X and Y axis titles
//   * XYY plots: a second, independent Y axis on the right (route a curve to it
//     by setting Curve::yAxis = 1)
//
// Format verified against LabPlot's own project files (project version 2.9,
// xmlVersion 7). Numeric columns are base64 of little-endian float64.
//
// Dependencies: zlib (for the standard gzip-compressed .lml). Define
// LABPLOT_NO_ZLIB to drop zlib and always emit uncompressed XML.
//
//   #define LABPLOT_WRITER_IMPL   // in exactly one .cpp before including
//   #include "labplot_writer.h"
// ---------------------------------------------------------------------------
#ifndef LABPLOT_WRITER_H
#define LABPLOT_WRITER_H

#include <string>
#include <vector>

namespace labplot {

enum class CurveType { Dots, Line, DotsAndLine, Bezier };

struct Color { int r = -1, g = -1, b = -1; };          // {-1,-1,-1} => auto
inline Color rgb(int r, int g, int b) { return Color{r, g, b}; }

struct Curve {
    std::string        name;                            // shown in the legend
    std::vector<double> x, y;                           // same length
    CurveType          type  = CurveType::Line;
    Color              color = {};                      // default: auto palette
    int                yAxis = 0;                       // 0 = left, 1 = right (XYY)
};

struct PlotSpec {
    std::string        xAxisTitle  = "x";
    std::string        yAxisTitle  = "y";
    std::string        y2AxisTitle = "y2";              // used only when XYY
    bool               legend      = true;
    std::vector<Curve> curves;
};

// Write `spec` to `path` (use the .lml extension). Returns false on I/O error,
// throws std::invalid_argument on inconsistent input.
bool writeLabPlotProject(const std::string& path, const PlotSpec& spec,
                         bool compress = true);

} // namespace labplot

// ===========================================================================
#ifdef LABPLOT_WRITER_IMPL

#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <utility>
#ifndef LABPLOT_NO_ZLIB
#include <zlib.h>
#endif

namespace labplot {
namespace detail {

// ---- base64 (standard alphabet, no line breaks) ---------------------------
inline std::string base64(const uint8_t* d, size_t n) {
    static const char* T =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve(((n + 2) / 3) * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (d[i] << 16) | (d[i + 1] << 8) | d[i + 2];
        o += T[(v>>18)&63]; o += T[(v>>12)&63]; o += T[(v>>6)&63]; o += T[v&63];
    }
    if (i < n) {
        uint32_t v = d[i] << 16;
        if (i + 1 < n) v |= d[i + 1] << 8;
        o += T[(v>>18)&63]; o += T[(v>>12)&63];
        o += (i + 1 < n) ? T[(v>>6)&63] : '='; o += '=';
    }
    return o;
}

inline std::string encodeDoubles(const std::vector<double>& v) {
    std::vector<uint8_t> b(v.size() * 8);
    for (size_t i = 0; i < v.size(); ++i) {
        uint64_t bits; std::memcpy(&bits, &v[i], 8);
        for (int k = 0; k < 8; ++k) b[i*8+k] = uint8_t((bits >> (8*k)) & 0xFF);
    }
    return base64(b.data(), b.size());
}

inline std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) switch (c) {
        case '&': o += "&amp;";  break;  case '<': o += "&lt;";  break;
        case '>': o += "&gt;";   break;  case '"': o += "&quot;";break;
        default:  o += c;
    }
    return o;
}

inline std::string rgbAttrs(const std::string& p, const Color& c) {
    std::ostringstream s;
    s << p << "_r=\"" << c.r << "\" " << p << "_g=\"" << c.g << "\" "
      << p << "_b=\"" << c.b << "\"";
    return s.str();
}

// axis / legend titles are stored as Qt rich text, XML-escaped inside <text>
inline std::string richText(const std::string& t, int pt) {
    std::ostringstream h;
    h << "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.0//EN\" "
         "\"http://www.w3.org/TR/REC-html40/strict.dtd\">"
         "<html><head><meta name=\"qrichtext\" content=\"1\" /></head>"
         "<body style=\" font-family:'Sans'; font-size:10pt; font-weight:400; "
         "font-style:normal;\"><p style=\" margin-top:0px; margin-bottom:0px; "
         "margin-left:0px; margin-right:0px; -qt-block-indent:0; text-indent:0px;\">"
         "<span style=\" font-size:" << pt << "pt; color:#000000;\">"
      << esc(t) << "</span></p></body></html>";
    return esc(h.str());
}

// LabPlot default colour palette (used when a curve colour is left as auto)
inline Color palette(int i) {
    static const Color P[] = {
        {28,113,216},{192,28,40},{38,162,105},{230,97,0},{145,65,172},
        {198,70,0},{134,94,60},{0,150,136},{119,135,0},{233,30,99}};
    return P[i % (int)(sizeof(P)/sizeof(P[0]))];
}

// map CurveType -> (lineType, symbolStyle)
// Compute [start,end] bounds fitted to the given data values, with a small
// margin so end points/markers aren't clipped at the axis. LabPlot uses the
// saved range on load (it does NOT re-autoscale), so these must fit the data
// or the curves render outside the visible plot area.
inline std::pair<double, double> fitRange(const std::vector<double>& vals) {
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for (double v : vals)
        if (std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); }
    if (!std::isfinite(lo) || !std::isfinite(hi))
        return {0.0, 1.0};                       // no finite data
    if (hi <= lo)                                // single value / flat data
        return {lo - 1.0, hi + 1.0};
    double pad = (hi - lo) * 0.02;               // 2% breathing room
    return {lo - pad, hi + pad};
}

// Format a double for XML with enough precision and no locale surprises.
inline std::string num(double v) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(15);
    o << v;
    return o.str();
}

inline void styleFor(CurveType t, int& lineType, int& symbol) {
    switch (t) {
        case CurveType::Dots:        lineType = 0; symbol = 1; break; // NoLine + Circle
        case CurveType::Line:        lineType = 1; symbol = 0; break; // Line
        case CurveType::DotsAndLine: lineType = 1; symbol = 1; break; // Line + Circle
        case CurveType::Bezier:      lineType = 8; symbol = 0; break; // SplineCubicNatural
    }
}

inline std::string columnXml(const std::string& name,
                             const std::vector<double>& data, int designation) {
    std::ostringstream s;
    s << "        <column name=\"" << esc(name) << "\" rows=\"" << data.size()
      << "\" designation=\"" << designation << "\" mode=\"0\" width=\"120\">\n"
         "          <comment></comment>\n"
         "          <input_filter><simple_filter name=\"InputFilter\" "
         "filter_name=\"String2DoubleFilter\"><comment></comment></simple_filter></input_filter>\n"
         "          <output_filter><simple_filter name=\"OutputFilter\" format=\"e\" "
         "digits=\"6\" filter_name=\"Double2StringFilter\"><comment></comment></simple_filter></output_filter>\n"
      << encodeDoubles(data) << "</column>\n";
    return s.str();
}

// One axis. orientation 0=horiz 1=vert. position 0=top 1=bottom 2=left 3=right.
inline std::string axisXml(const std::string& name, int orientation, int position,
                           int plotRangeIndex, const std::string& title,
                           bool showLabels) {
    std::ostringstream s;
    s << "          <axis name=\"" << esc(name) << "\">\n"
         "            <comment></comment>\n"
         "            <general rangeType=\"0\" orientation=\"" << orientation
      << "\" position=\"" << position << "\" scale=\"0\" offset=\"0\" "
         "logicalPosition=\"0\" start=\"0\" end=\"1\" majorTickStartOffset=\"0\" "
         "scalingFactor=\"1\" zeroOffset=\"0\" showScaleOffset=\"1\" "
         "titleOffsetX=\"7.05556\" titleOffsetY=\"7.05556\" plotRangeIndex=\""
      << plotRangeIndex << "\" visible=\"1\"/>\n"
         "            <textLabel name=\"" << esc(name) << "\">\n"
         "              <comment></comment>\n"
         "              <geometry x=\"0\" y=\"0\" horizontalPosition=\"1\" "
         "verticalPosition=\"1\" horizontalAlignment=\"1\" verticalAlignment=\"1\" "
         "rotationAngle=\"0\" plotRangeIndex=\"0\" visible=\"1\" coordinateBinding=\"0\" "
         "logicalPosX=\"0\" logicalPosY=\"0\"/>\n"
         "              <text>" << richText(title, 18) << "</text>\n"
         "              <textPlaceholder></textPlaceholder>\n"
         "              <format placeholder=\"0\" mode=\"0\" fontFamily=\"Sans\" "
         "fontSize=\"-1\" fontPointSize=\"18\" fontWeight=\"50\" fontItalic=\"0\" "
         "fontColor_r=\"0\" fontColor_g=\"0\" fontColor_b=\"0\" backgroundColor_r=\"255\" "
         "backgroundColor_g=\"255\" backgroundColor_b=\"255\"/>\n"
         "              <border borderShape=\"0\" style=\"1\" color_r=\"0\" color_g=\"0\" "
         "color_b=\"0\" width=\"3.53\" borderOpacity=\"1\"/>\n"
         "            </textLabel>\n"
         "            <line style=\"1\" color_r=\"0\" color_g=\"0\" color_b=\"0\" "
         "width=\"3.53\" opacity=\"1\" arrowType=\"0\" arrowPosition=\"1\" arrowSize=\"35.28\"/>\n"
         "            <majorTicks direction=\"1\" type=\"0\" number=\"6\" increment=\"0\" "
         "majorTicksColumn=\"\" length=\"21.17\" style=\"1\" color_r=\"0\" color_g=\"0\" "
         "color_b=\"0\" width=\"3.53\" opacity=\"1\"/>\n"
         "            <minorTicks direction=\"1\" type=\"0\" number=\"1\" increment=\"0\" "
         "minorTicksColumn=\"\" length=\"10.58\" style=\"1\" color_r=\"0\" color_g=\"0\" "
         "color_b=\"0\" width=\"3.53\" opacity=\"1\"/>\n"
         "            <labels position=\"" << (showLabels ? 2 : 0)
      << "\" offset=\"17.64\" rotation=\"0\" textType=\"0\" labelsTextColumn=\"\" "
         "format=\"0\" precision=\"0\" autoPrecision=\"1\" "
         "dateTimeFormat=\"yyyy-MM-dd hh:mm:ss\" color_r=\"0\" color_g=\"0\" color_b=\"0\" "
         "fontFamily=\"Sans\" fontSize=\"-1\" fontPointSize=\"14\" fontWeight=\"50\" "
         "fontItalic=\"0\" prefix=\"\" suffix=\"\" opacity=\"1\" backgroundType=\"0\" "
         "backgroundColor_r=\"255\" backgroundColor_g=\"255\" backgroundColor_b=\"255\"/>\n"
         "            <majorGrid style=\"0\" color_r=\"200\" color_g=\"200\" color_b=\"200\" "
         "width=\"3.53\" opacity=\"1\"/>\n"
         "            <minorGrid style=\"0\" color_r=\"200\" color_g=\"200\" color_b=\"200\" "
         "width=\"3.53\" opacity=\"1\"/>\n"
         "          </axis>\n";
    return s.str();
}

inline std::string legendXml() {
    return
      "          <cartesianPlotLegend name=\"legend\">\n"
      "            <comment></comment>\n"
      "            <general color_r=\"0\" color_g=\"0\" color_b=\"0\" fontFamily=\"Sans\" "
      "fontSize=\"20\" fontPointSize=\"-1\" fontWeight=\"50\" fontItalic=\"0\" "
      "columnMajor=\"1\" lineSymbolWidth=\"100\" visible=\"1\"/>\n"
      "            <geometry x=\"0\" y=\"0\" horizontalPosition=\"2\" verticalPosition=\"0\" "
      "rotation=\"0\"/>\n"
      "            <background type=\"0\" colorStyle=\"0\" imageStyle=\"1\" brushStyle=\"1\" "
      "firstColor_r=\"255\" firstColor_g=\"255\" firstColor_b=\"255\" secondColor_r=\"0\" "
      "secondColor_g=\"0\" secondColor_b=\"0\" fileName=\"\" opacity=\"1\"/>\n"
      "            <border style=\"1\" color_r=\"0\" color_g=\"0\" color_b=\"0\" width=\"3.53\" "
      "borderOpacity=\"1\" borderCornerRadius=\"0\"/>\n"
      "            <layout topMargin=\"20\" bottomMargin=\"20\" leftMargin=\"20\" "
      "rightMargin=\"20\" verticalSpacing=\"10\" horizontalSpacing=\"10\" columnCount=\"1\"/>\n"
      "          </cartesianPlotLegend>\n";
}

inline std::string curveXml(const Curve& c, const std::string& xPath,
                            const std::string& yPath, const Color& col) {
    int lineType, symbol; styleFor(c.type, lineType, symbol);
    std::ostringstream s;
    s << "          <xyCurve name=\"" << esc(c.name) << "\">\n"
         "            <comment></comment>\n"
         "            <general xColumn=\"" << esc(xPath) << "\" yColumn=\"" << esc(yPath)
      << "\" plotRangeIndex=\"" << c.yAxis << "\" legendVisible=\"1\" visible=\"1\"/>\n"
         "            <lines type=\"" << lineType << "\" skipGaps=\"0\" increasingXOnly=\"0\" "
         "interpolationPointsCount=\"1\" style=\"1\" " << rgbAttrs("color", col)
      << " width=\"3.53\" opacity=\"1\"/>\n"
         "            <dropLines type=\"0\" style=\"1\" " << rgbAttrs("color", col)
      << " width=\"3.53\" opacity=\"1\"/>\n"
         "            <symbols symbolsStyle=\"" << symbol << "\" opacity=\"1\" rotation=\"0\" "
         "size=\"8\" brush_style=\"1\" " << rgbAttrs("brush_color", col)
      << " style=\"1\" " << rgbAttrs("color", col) << " width=\"0\"/>\n"
         "            <values type=\"0\" valuesColumn=\"\" position=\"0\" distance=\"5\" "
         "rotation=\"0\" opacity=\"1\" numericFormat=\"f\" dateTimeFormat=\"yyyy-MM-dd\" "
         "precision=\"2\" prefix=\"\" suffix=\"\" color_r=\"0\" color_g=\"0\" color_b=\"0\" "
         "fontFamily=\"Sans\" fontSize=\"10\" fontPointSize=\"-1\" fontWeight=\"50\" fontItalic=\"0\"/>\n"
         "            <filling position=\"0\" type=\"0\" colorStyle=\"0\" imageStyle=\"1\" "
         "brushStyle=\"1\" " << rgbAttrs("firstColor", col)
      << " secondColor_r=\"0\" secondColor_g=\"0\" secondColor_b=\"0\" fileName=\"\" opacity=\"1\"/>\n"
         "            <errorBars xErrorType=\"0\" xErrorPlusColumn=\"\" xErrorMinusColumn=\"\" "
         "yErrorType=\"0\" yErrorPlusColumn=\"\" yErrorMinusColumn=\"\" type=\"0\" capSize=\"10\" "
         "style=\"1\" " << rgbAttrs("color", col) << " width=\"3.53\" opacity=\"1\"/>\n"
         "          </xyCurve>\n";
    return s.str();
}

#ifndef LABPLOT_NO_ZLIB
inline std::string gzip(const std::string& in) {
    z_stream z{};
    if (deflateInit2(&z, Z_BEST_COMPRESSION, Z_DEFLATED, 15|16, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK)
        throw std::runtime_error("deflateInit2 failed");
    z.next_in = (Bytef*)in.data(); z.avail_in = (uInt)in.size();
    std::string out; char buf[32768]; int r;
    do {
        z.next_out = (Bytef*)buf; z.avail_out = sizeof(buf);
        r = deflate(&z, Z_FINISH);
        out.append(buf, sizeof(buf) - z.avail_out);
    } while (r == Z_OK);
    deflateEnd(&z);
    if (r != Z_STREAM_END) throw std::runtime_error("gzip failed");
    return out;
}
#endif

} // namespace detail

// NOTE: intentionally NOT inline. Define LABPLOT_WRITER_IMPL in exactly one
// translation unit (e.g. src/labplot_writer.cpp) so this symbol is emitted
// once — that TU is what the static library is built from.
bool writeLabPlotProject(const std::string& path, const PlotSpec& spec,
                         bool compress) {
    using namespace detail;
    if (spec.curves.empty())
        throw std::invalid_argument("no curves");
    bool xyy = false;
    for (const auto& c : spec.curves) {
        if (c.x.size() != c.y.size())
            throw std::invalid_argument("curve '" + c.name + "': x/y length mismatch");
        if (c.yAxis == 1) xyy = true;
    }

    // Fit axis ranges to the data (LabPlot uses the saved range on load).
    std::vector<double> allX, y0, y1;
    for (const auto& c : spec.curves) {
        allX.insert(allX.end(), c.x.begin(), c.x.end());
        (c.yAxis == 1 ? y1 : y0).insert((c.yAxis == 1 ? y1 : y0).end(),
                                        c.y.begin(), c.y.end());
    }
    auto xR  = fitRange(allX);
    auto y0R = fitRange(y0);
    auto y1R = fitRange(y1);

    const std::string ss = "Spreadsheet";
    std::ostringstream xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE LabPlotXML>\n"
           "<project version=\"2.9.0\" xmlVersion=\"7\" name=\"Project\" author=\"\" saveCalculations=\"1\">\n"
           "  <comment></comment>\n";

    // ---- spreadsheet: x_i / y_i columns per curve ----
    xml << "  <child_aspect>\n    <spreadsheet name=\"" << ss << "\">\n"
           "      <comment></comment>\n";
    for (size_t i = 0; i < spec.curves.size(); ++i) {
        xml << columnXml("x" + std::to_string(i+1), spec.curves[i].x, 1);
        xml << columnXml("y" + std::to_string(i+1), spec.curves[i].y, 2);
    }
    xml << "    </spreadsheet>\n  </child_aspect>\n";

    // ---- worksheet -> cartesianPlot ----
    xml << "  <child_aspect>\n    <worksheet name=\"Worksheet\">\n"
           "      <comment></comment>\n"
           "      <geometry x=\"0\" y=\"0\" width=\"1000\" height=\"700\" useViewSize=\"0\"/>\n"
           "      <layout layout=\"0\" topMargin=\"50\" bottomMargin=\"50\" leftMargin=\"50\" "
           "rightMargin=\"50\" verticalSpacing=\"50\" horizontalSpacing=\"50\" columnCount=\"1\" rowCount=\"1\"/>\n"
           "      <background type=\"0\" colorStyle=\"0\" imageStyle=\"1\" brushStyle=\"1\" "
           "firstColor_r=\"255\" firstColor_g=\"255\" firstColor_b=\"255\" secondColor_r=\"0\" "
           "secondColor_g=\"0\" secondColor_b=\"0\" fileName=\"\" opacity=\"1\"/>\n"
           "      <plotProperties plotsLocked=\"0\" cartesianPlotActionMode=\"0\" cartesianPlotCursorMode=\"1\"/>\n"
           "      <cartesianPlot name=\"Plot\">\n"
           "          <comment></comment>\n"
           "          <geometry x=\"50\" y=\"50\" width=\"900\" height=\"600\" visible=\"1\"/>\n"
           "          <xRanges><xRange autoScale=\"1\" start=\"" << num(xR.first)
        << "\" end=\"" << num(xR.second) << "\" scale=\"0\" format=\"0\" "
           "dateTimeFormat=\"yyyy-MM-dd hh:mm:ss\"/></xRanges>\n"
           "          <yRanges>\n"
           "            <yRange autoScale=\"1\" start=\"" << num(y0R.first)
        << "\" end=\"" << num(y0R.second) << "\" scale=\"0\" format=\"0\" "
           "dateTimeFormat=\"yyyy-MM-dd hh:mm:ss\"/>\n";
    if (xyy)
        xml << "            <yRange autoScale=\"1\" start=\"" << num(y1R.first)
            << "\" end=\"" << num(y1R.second) << "\" scale=\"0\" format=\"0\" "
               "dateTimeFormat=\"yyyy-MM-dd hh:mm:ss\"/>\n";
    xml << "          </yRanges>\n"
           "          <coordinateSystems defaultCoordinateSystem=\"0\" horizontalPadding=\"150\" "
           "verticalPadding=\"150\" rightPadding=\"150\" bottomPadding=\"150\" symmetricPadding=\"1\" niceExtend=\"1\">\n"
           "            <coordinateSystem xIndex=\"0\" yIndex=\"0\"/>\n";
    if (xyy)
        xml << "            <coordinateSystem xIndex=\"0\" yIndex=\"1\"/>\n";
    xml << "          </coordinateSystems>\n"
           "          <plotArea name=\"plot area\">\n"
           "            <comment></comment>\n"
           "            <background type=\"0\" colorStyle=\"0\" imageStyle=\"1\" brushStyle=\"1\" "
           "firstColor_r=\"255\" firstColor_g=\"255\" firstColor_b=\"255\" secondColor_r=\"0\" "
           "secondColor_g=\"0\" secondColor_b=\"0\" fileName=\"\" opacity=\"1\"/>\n"
           "            <border style=\"1\" color_r=\"0\" color_g=\"0\" color_b=\"0\" width=\"3.53\" "
           "borderType=\"15\" borderOpacity=\"1\" borderCornerRadius=\"0\"/>\n"
           "          </plotArea>\n";

    // ---- axes ----
    xml << axisXml("x", 0, 1, 0, spec.xAxisTitle, true);      // bottom
    xml << axisXml("y", 1, 2, 0, spec.yAxisTitle, true);      // left
    if (xyy)
        xml << axisXml("y2", 1, 3, 1, spec.y2AxisTitle, true); // right (2nd range)

    // ---- legend ----
    if (spec.legend) xml << legendXml();

    // ---- curves ----
    for (size_t i = 0; i < spec.curves.size(); ++i) {
        const Curve& c = spec.curves[i];
        Color col = (c.color.r < 0) ? palette((int)i) : c.color;
        std::string xp = "Project/" + ss + "/x" + std::to_string(i+1);
        std::string yp = "Project/" + ss + "/y" + std::to_string(i+1);
        xml << curveXml(c, xp, yp, col);
    }

    xml << "      </cartesianPlot>\n"
           "    </worksheet>\n  </child_aspect>\n</project>\n";

    std::string payload = xml.str();
#ifndef LABPLOT_NO_ZLIB
    if (compress) payload = gzip(payload);
#else
    (void)compress;
#endif
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(payload.data(), (std::streamsize)payload.size());
    return f.good();
}

} // namespace labplot
#endif // LABPLOT_WRITER_IMPL
#endif // LABPLOT_WRITER_H
