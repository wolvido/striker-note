#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace striker::flow {
struct Point { double x{}, y{}; };
enum class Shape { box, rounded, stadium, circle, diamond };
struct Node {
    std::u16string label;
    Shape shape{};
    Point center, size;
};
struct Curve { Point first, second, end; };
struct Edge {
    int from{}, to{};
    std::u16string label;
    bool arrow{true}, dotted{};
    Point labelCenter, labelSize, start, tip;
    std::vector<Curve> path;
};
struct Chart {
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    Point size;
};
using Measure = std::function<Point(std::u16string_view, bool)>;
// Returns no scene if the whole diagram cannot be represented.
std::optional<Chart> layout(std::u16string_view source, const Measure& measure);
}
