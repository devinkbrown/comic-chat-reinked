#pragma once
#include <span>
#include "../v2.5-beta-1-modern/comic_wire.h"
#include <vector>
namespace woodring {
struct Point { int x, y; };
struct DashPoint {Point at; bool ink;};
struct Line { int left, width; };
struct Bounds { int left, top, right, bottom; };
Bounds bounds(std::span<const Line> lines, int height, int baseAdd, int topOffset, classic_wire::Mode mode=classic_wire::Mode::say);
struct Layout {
    int lineHeight, baseAdd, topOffset, textBottom;
    int routeLeft, routeRight;
    Point origin, speaker;
};
// Balloon-local TWIPS with positive Y upwards. The first point starts the
// path. Each following group of three is a cubic Bezier segment.
std::vector<Point> path(std::span<const Line> lines, const Layout& layout, classic_wire::Mode mode=classic_wire::Mode::say, std::vector<DashPoint>* dashes=nullptr);
std::vector<Bounds> thoughtTail(const Layout& layout);
}
