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
// ---------------------------------------------------------------------------
#pragma once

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
