#include "labplot_writer.h"

#include <gtest/gtest.h>

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace labplot;

// --------------------------------------------------------------------------
// Small helpers: the writer emits gzip by default, so the content tests use
// compress=false to inspect the XML as plain text. No zlib needed here.
// --------------------------------------------------------------------------
namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// write with compress=false and return the XML text
std::string writeXml(const PlotSpec& spec, const std::string& path = "t.lml") {
    EXPECT_TRUE(writeLabPlotProject(path, spec, /*compress=*/false));
    return slurp(path);
}

int count(const std::string& hay, const std::string& needle) {
    int c = 0;
    for (size_t p = 0; (p = hay.find(needle, p)) != std::string::npos; p += needle.size())
        ++c;
    return c;
}

// isolate a single <xyCurve name="..."> ... </xyCurve> block
std::string curveBlock(const std::string& xml, const std::string& name) {
    std::string key = "<xyCurve name=\"" + name + "\">";
    auto p = xml.find(key);
    if (p == std::string::npos) return "";
    auto e = xml.find("</xyCurve>", p);
    return xml.substr(p, e - p);
}

// read attr value that follows the first occurrence of `marker`
std::string attrAfter(const std::string& s, const std::string& marker,
                      const std::string& attr) {
    auto p = s.find(marker);
    if (p == std::string::npos) return "";
    auto a = s.find(attr + "=\"", p);
    if (a == std::string::npos) return "";
    a += attr.size() + 2;
    return s.substr(a, s.find('"', a) - a);
}

std::vector<uint8_t> b64decode(const std::string& in) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    int buf = 0, bits = 0;
    for (char c : in) {
        if (c == '=') break;
        int v = val(c);
        if (v < 0) continue;               // skip whitespace/newlines
        buf = (buf << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((buf >> bits) & 0xFF); }
    }
    return out;
}

// decode a spreadsheet column back into doubles
std::vector<double> decodeColumn(const std::string& xml, const std::string& col) {
    auto p = xml.find("<column name=\"" + col + "\"");
    auto of = xml.find("</output_filter>", p) + std::strlen("</output_filter>");
    auto end = xml.find("</column>", of);
    std::string payload = xml.substr(of, end - of), b64;
    for (char c : payload) if (!std::isspace((unsigned char)c)) b64 += c;
    auto bytes = b64decode(b64);
    std::vector<double> out(bytes.size() / 8);
    for (size_t i = 0; i < out.size(); ++i) {
        uint64_t bits = 0;
        for (int k = 0; k < 8; ++k) bits |= uint64_t(bytes[i * 8 + k]) << (8 * k);
        std::memcpy(&out[i], &bits, 8);
    }
    return out;
}

PlotSpec twoLineSpec() {
    PlotSpec s;
    s.xAxisTitle = "Time (s)";
    s.yAxisTitle = "Amplitude";
    s.curves.push_back({"a", {0, 1, 2, 3}, {0, 1, 4, 9}, CurveType::Line, rgb(10, 20, 30)});
    s.curves.push_back({"b", {0, 1, 2, 3}, {9, 4, 1, 0}, CurveType::Line, {}});
    return s;
}

} // namespace

// --------------------------------------------------------------------------
// Basic I/O
// --------------------------------------------------------------------------
TEST(Io, WriteReturnsTrueAndCreatesFile) {
    ASSERT_TRUE(writeLabPlotProject("basic.lml", twoLineSpec()));
    EXPECT_FALSE(slurp("basic.lml").empty());
}

TEST(Io, CompressedOutputHasGzipMagic) {
    ASSERT_TRUE(writeLabPlotProject("gz.lml", twoLineSpec(), /*compress=*/true));
    std::string data = slurp("gz.lml");
    ASSERT_GE(data.size(), 2u);
    EXPECT_EQ((unsigned char)data[0], 0x1f);
    EXPECT_EQ((unsigned char)data[1], 0x8b);
}

TEST(Io, UncompressedOutputIsXml) {
    std::string xml = writeXml(twoLineSpec());
    EXPECT_EQ(xml.rfind("<?xml", 0), 0u);            // starts with <?xml
    EXPECT_NE(xml.find("<!DOCTYPE LabPlotXML>"), std::string::npos);
    EXPECT_NE(xml.find("<project version="), std::string::npos);
}

TEST(Io, CompressedOutputXYY) {
    PlotSpec s;
    s.yAxisTitle  = "Temperature (°C)";   // left axis
    s.y2AxisTitle = "Pressure (kPa)";     // right axis
    s.curves.push_back({"temp",     {0, 1, 2, 3}, {0, 1, 4, 9}, CurveType::Line, {}, 0});
    s.curves.push_back({"pressure", {0, 1, 2, 3}, {9, 4, 1, 0}, CurveType::Line, {}, 1});
    ASSERT_TRUE(writeLabPlotProject("xyy.lml", s));
}

// --------------------------------------------------------------------------
// Structure
// --------------------------------------------------------------------------
TEST(Structure, CurveCountMatches) {
    std::string xml = writeXml(twoLineSpec());
    EXPECT_EQ(count(xml, "<xyCurve "), 2);
    EXPECT_EQ(count(xml, "<column "), 4);            // x/y per curve
}

TEST(Structure, LegendPresentWhenEnabled) {
    PlotSpec s = twoLineSpec(); s.legend = true;
    EXPECT_EQ(count(writeXml(s), "<cartesianPlotLegend"), 1);
}

TEST(Structure, LegendAbsentWhenDisabled) {
    PlotSpec s = twoLineSpec(); s.legend = false;
    EXPECT_EQ(count(writeXml(s), "<cartesianPlotLegend"), 0);
}

TEST(Structure, AxisTitlesEmbedded) {
    PlotSpec s = twoLineSpec();
    s.xAxisTitle = "TimeAxisXYZ";
    s.yAxisTitle = "ValueAxisXYZ";
    std::string xml = writeXml(s);
    // titles are stored XML-escaped inside the axis rich text
    EXPECT_NE(xml.find("TimeAxisXYZ"), std::string::npos);
    EXPECT_NE(xml.find("ValueAxisXYZ"), std::string::npos);
}

// --------------------------------------------------------------------------
// Per-curve plot-type mapping  (lineType / symbolStyle)
// --------------------------------------------------------------------------
TEST(CurveType, Line) {
    PlotSpec s; s.curves.push_back({"c", {0, 1}, {0, 1}, CurveType::Line});
    std::string b = curveBlock(writeXml(s), "c");
    EXPECT_EQ(attrAfter(b, "<lines type=", "type"), "1");
    EXPECT_EQ(attrAfter(b, "<symbols ", "symbolsStyle"), "0");
}

TEST(CurveType, Dots) {
    PlotSpec s; s.curves.push_back({"c", {0, 1}, {0, 1}, CurveType::Dots});
    std::string b = curveBlock(writeXml(s), "c");
    EXPECT_EQ(attrAfter(b, "<lines type=", "type"), "0");   // NoLine
    EXPECT_EQ(attrAfter(b, "<symbols ", "symbolsStyle"), "1"); // Circle
}

TEST(CurveType, DotsAndLine) {
    PlotSpec s; s.curves.push_back({"c", {0, 1}, {0, 1}, CurveType::DotsAndLine});
    std::string b = curveBlock(writeXml(s), "c");
    EXPECT_EQ(attrAfter(b, "<lines type=", "type"), "1");
    EXPECT_EQ(attrAfter(b, "<symbols ", "symbolsStyle"), "1");
}

TEST(CurveType, BezierMapsToCubicSpline) {
    PlotSpec s; s.curves.push_back({"c", {0, 1}, {0, 1}, CurveType::Bezier});
    std::string b = curveBlock(writeXml(s), "c");
    EXPECT_EQ(attrAfter(b, "<lines type=", "type"), "8");   // SplineCubicNatural
    EXPECT_EQ(attrAfter(b, "<symbols ", "symbolsStyle"), "0");
}

// --------------------------------------------------------------------------
// Colours
// --------------------------------------------------------------------------
TEST(Color, CustomColorHonored) {
    PlotSpec s; s.curves.push_back({"c", {0, 1}, {0, 1}, CurveType::Line, rgb(11, 22, 33)});
    std::string b = curveBlock(writeXml(s), "c");
    EXPECT_EQ(attrAfter(b, "<lines type=", "color_r"), "11");
    EXPECT_EQ(attrAfter(b, "<lines type=", "color_g"), "22");
    EXPECT_EQ(attrAfter(b, "<lines type=", "color_b"), "33");
}

TEST(Color, AutoColorsDifferBetweenCurves) {
    PlotSpec s;
    s.curves.push_back({"a", {0, 1}, {0, 1}, CurveType::Line, {}});
    s.curves.push_back({"b", {0, 1}, {1, 0}, CurveType::Line, {}});
    std::string xml = writeXml(s);
    std::string ba = curveBlock(xml, "a"), bb = curveBlock(xml, "b");
    std::string ca = attrAfter(ba, "<lines type=", "color_r") +
                     attrAfter(ba, "<lines type=", "color_g");
    std::string cb = attrAfter(bb, "<lines type=", "color_r") +
                     attrAfter(bb, "<lines type=", "color_g");
    EXPECT_NE(ca, cb);
}

// --------------------------------------------------------------------------
// XYY: second independent Y axis
// --------------------------------------------------------------------------
TEST(Xyy, StandardPlotHasSingleYRange) {
    std::string xml = writeXml(twoLineSpec());
    EXPECT_EQ(count(xml, "<yRange "), 1);
    EXPECT_EQ(count(xml, "<coordinateSystem "), 1);
    EXPECT_EQ(count(xml, "<axis "), 2);              // bottom-x, left-y
}

TEST(Xyy, SecondYAxisAddsRangeCoordSystemAndAxis) {
    PlotSpec s;
    s.y2AxisTitle = "right";
    s.curves.push_back({"left",  {0, 1, 2}, {1, 2, 3}, CurveType::Line, {}, 0});
    s.curves.push_back({"right", {0, 1, 2}, {30, 20, 10}, CurveType::Line, {}, 1});
    std::string xml = writeXml(s);
    EXPECT_EQ(count(xml, "<yRange "), 2);
    EXPECT_EQ(count(xml, "<coordinateSystem "), 2);
    EXPECT_EQ(count(xml, "<axis "), 3);              // + right-y
    // second coordinate system maps to the second y range
    EXPECT_NE(xml.find("<coordinateSystem xIndex=\"0\" yIndex=\"1\"/>"), std::string::npos);
}

TEST(Xyy, CurvesRouteToCorrectYAxis) {
    PlotSpec s;
    s.curves.push_back({"left",  {0, 1}, {1, 2}, CurveType::Line, {}, 0});
    s.curves.push_back({"right", {0, 1}, {3, 4}, CurveType::Line, {}, 1});
    std::string xml = writeXml(s);
    EXPECT_EQ(attrAfter(curveBlock(xml, "left"),  "<general ", "plotRangeIndex"), "0");
    EXPECT_EQ(attrAfter(curveBlock(xml, "right"), "<general ", "plotRangeIndex"), "1");
}

TEST(Xyy, RightAxisIsPositionedRightOnSecondRange) {
    PlotSpec s;
    s.curves.push_back({"l", {0, 1}, {1, 2}, CurveType::Line, {}, 0});
    s.curves.push_back({"r", {0, 1}, {3, 4}, CurveType::Line, {}, 1});
    std::string xml = writeXml(s);
    auto p = xml.find("<axis name=\"y2\">");
    ASSERT_NE(p, std::string::npos);
    std::string block = xml.substr(p, xml.find("</axis>", p) - p);
    EXPECT_EQ(attrAfter(block, "<general ", "orientation"), "1");    // vertical
    EXPECT_EQ(attrAfter(block, "<general ", "position"), "3");       // right
    EXPECT_EQ(attrAfter(block, "<general ", "plotRangeIndex"), "1"); // 2nd range
}

// --------------------------------------------------------------------------
// Data integrity
// --------------------------------------------------------------------------
TEST(Data, RoundTripsExactly) {
    std::vector<double> xs, ys;
    for (int i = 0; i <= 200; ++i) { double t = i * 0.05; xs.push_back(t); ys.push_back(std::sin(t)); }
    PlotSpec s; s.curves.push_back({"sine", xs, ys, CurveType::Line});
    std::string xml = writeXml(s);

    auto dx = decodeColumn(xml, "x1");
    auto dy = decodeColumn(xml, "y1");
    ASSERT_EQ(dx.size(), xs.size());
    ASSERT_EQ(dy.size(), ys.size());
    for (size_t i = 0; i < xs.size(); ++i) {
        EXPECT_DOUBLE_EQ(dx[i], xs[i]);
        EXPECT_DOUBLE_EQ(dy[i], ys[i]);
    }
}

// --------------------------------------------------------------------------
// Range fitting (regression: LabPlot uses the saved range on load and does
// NOT re-autoscale, so a hardcoded [0,1] range hides data outside it).
// --------------------------------------------------------------------------
namespace {
std::pair<double,double> readRange(const std::string& xml, const std::string& tag) {
    auto p = xml.find("<" + tag + " ");
    std::string block = xml.substr(p, xml.find('>', p) - p);
    return {std::stod(attrAfter(block, "<" + tag + " ", "start")),
            std::stod(attrAfter(block, "<" + tag + " ", "end"))};
}
}

TEST(Range, FitsDataNotUnitBox) {
    PlotSpec s;
    s.curves.push_back({"c", {0, 5, 10}, {-1, 0, 1}, CurveType::Line});
    std::string xml = writeXml(s);
    auto xr = readRange(xml, "xRange");
    auto yr = readRange(xml, "yRange");
    // range must contain the data extent (not the old hardcoded 0..1)
    EXPECT_LE(xr.first, 0.0);   EXPECT_GE(xr.second, 10.0);
    EXPECT_LE(yr.first, -1.0);  EXPECT_GE(yr.second, 1.0);
    // and must not be the degenerate unit box
    EXPECT_FALSE(xr.first == 0.0 && xr.second == 1.0);
}

TEST(Range, SecondYAxisFitsItsOwnData) {
    PlotSpec s;
    s.curves.push_back({"left",  {0, 1}, {0, 2},      CurveType::Line, {}, 0});
    s.curves.push_back({"right", {0, 1}, {100, 300},  CurveType::Line, {}, 1});
    std::string xml = writeXml(s);
    // there are two yRange elements; the second must cover the right-axis data
    auto p2 = xml.find("<yRange ", xml.find("<yRange ") + 1);
    std::string b2 = xml.substr(p2, xml.find('>', p2) - p2);
    double lo = std::stod(attrAfter(b2, "<yRange ", "start"));
    double hi = std::stod(attrAfter(b2, "<yRange ", "end"));
    EXPECT_LE(lo, 100.0);
    EXPECT_GE(hi, 300.0);
}

TEST(Range, FlatDataDoesNotProduceDegenerateRange) {
    PlotSpec s;
    s.curves.push_back({"c", {0, 1, 2}, {5, 5, 5}, CurveType::Line}); // constant y
    std::string xml = writeXml(s);
    auto yr = readRange(xml, "yRange");
    EXPECT_LT(yr.first, yr.second);   // must not be start==end
}

// --------------------------------------------------------------------------
// Error handling
// --------------------------------------------------------------------------
TEST(Errors, ThrowsOnXYLengthMismatch) {
    PlotSpec s; s.curves.push_back({"bad", {0, 1, 2}, {0, 1}, CurveType::Line});
    EXPECT_THROW(writeLabPlotProject("bad.lml", s), std::invalid_argument);
}

TEST(Errors, ThrowsOnNoCurves) {
    PlotSpec s;
    EXPECT_THROW(writeLabPlotProject("empty.lml", s), std::invalid_argument);
}
