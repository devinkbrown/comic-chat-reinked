#include "woodring.h"
#include <algorithm>
#include <memory>
#include "../v2.5-beta-1-modern/spline_platform.h"
#include "../v2.5-beta-1-modern/spline.h"
#include "../v2.5-beta-1-modern/vector2d.h"
#include "../v2.5-beta-1-modern/woodring_geometry.h"
#include "../v2.5-beta-1-modern/arc_geometry.h"

#include "../v2.5-beta-1-modern/woodring_dash.h"
void int_bezier_flatten(POINT*,int (*)(DPOINT*,void*),void*);

namespace woodring {
namespace {
struct PathSink {
    std::vector<Point> points;
    void PolyBezierTo(const POINT* p, int count) {
        for (int i = 0; i < count; ++i) points.push_back({p[i].x, p[i].y});
    }
    void LineTo(POINT p) {
        const auto from = points.back();
        points.insert(points.end(), {from, {p.x, p.y}, {p.x, p.y}});
    }
};
struct DashSink {
    std::vector<DashPoint>& lines;
    void LineTo(POINT p) {lines.push_back({{p.x,p.y},true});}
    void MoveTo(POINT p) {lines.push_back({{p.x,p.y},false});}
};
struct DashState {
    DashSink* dc;
    POINT lastPoint;
    bool inDash{true};
    int partialDist{},arrayIndex{},nIndices{2},dashArray[2]{100,100};
};
int sampleDash(DPOINT* p,void* state) {
    woodring_geometry::dashSeg(dpoint_to_point(*p),*static_cast<DashState*>(state));
    return 0;
}
std::unique_ptr<CSpline> contour(std::span<const Line> lines, int height, int baseAdd, int topOffset) {
    std::vector<woodring_geometry::Line> measured;
    for (const auto& line : lines) measured.push_back({line.left, line.width});
    return std::unique_ptr<CSpline>(woodring_geometry::create(measured, {height,baseAdd,topOffset}));
}
Bounds cloudBounds(const CSpline& spline) {
    const auto start = spline.cps[0];
    Bounds b{start.x,start.y,start.x,start.y};
    for (int i = 1; i < spline.nCps; ++i) {
        const auto pt = spline.cps[i];
        b = {std::min(b.left,int(pt.x)), std::max(b.top,int(pt.y)),
             std::max(b.right,int(pt.x)), std::min(b.bottom,int(pt.y))};
    }
    return b;
}
}
Bounds bounds(std::span<const Line> lines, int height, int baseAdd, int topOffset, classic_wire::Mode mode) {
    if (mode==classic_wire::Mode::action && !lines.empty()) {
        int width=0;
        for (auto line : lines) width=std::max(width,line.width);
        return {-90,50,width+90,-int(lines.size())*height-baseAdd-50};
    }
    return lines.empty() ? Bounds{} : cloudBounds(*contour(lines,height,baseAdd,topOffset));
}
std::vector<Point> path(std::span<const Line> lines, const Layout& layout, classic_wire::Mode mode,std::vector<DashPoint>* dashes) {
    if (lines.empty()) return {};
    if (mode==classic_wire::Mode::action) {
        const auto b=bounds(lines,layout.lineHeight,layout.baseAdd,layout.topOffset,mode);
        PathSink rectangle;
        rectangle.points.push_back({b.left,b.bottom});
        rectangle.LineTo({b.left,b.top}); rectangle.LineTo({b.right,b.top});
        rectangle.LineTo({b.right,b.bottom}); rectangle.LineTo({b.left,b.bottom});
        return std::move(rectangle.points);
    }
    auto spline = contour(lines,layout.lineHeight,layout.baseAdd,layout.topOffset);
    if (mode==classic_wire::Mode::think) {
        spline->ComputeBezpts();
        PathSink cloud;
        cloud.PolyBezierTo(spline->bezpts,spline->BezierCount());
        return std::move(cloud.points);
    }
    const auto last = lines.back();
    const int bottom = cloudBounds(*spline).bottom;
    auto tail = woodring_geometry::addArrow(spline.get(), {last.left,last.width}, layout.textBottom,
        bottom + layout.origin.y, layout.routeLeft, layout.routeRight,
        {layout.origin.x, layout.origin.y}, {layout.speaker.x, layout.speaker.y});
    if (mode==classic_wire::Mode::whisper && dashes) {
        DashSink drawing{*dashes};
        DashState dash{&drawing,spline->bezpts[0]};
        drawing.MoveTo(dash.lastPoint);
        for (int i=0;i<spline->BezierCount()-1;i+=3) int_bezier_flatten(spline->bezpts+i,sampleDash,&dash);
        woodring_geometry::dashArc(dash,tail.left,tail.tip,tail.altitude);
        woodring_geometry::dashArc(dash,tail.tip,tail.right,-tail.altitude);
    }
    PathSink sink;
    sink.PolyBezierTo(spline->bezpts, spline->BezierCount());
    woodring_geometry::DrawArc2(&sink, tail.left, tail.tip, tail.altitude);
    woodring_geometry::DrawArc2(&sink, tail.tip, tail.right, -tail.altitude);
    return std::move(sink.points);
}
std::vector<Bounds> thoughtTail(const Layout& layout) {
    std::vector<Bounds> result;
    woodring_geometry::thoughtTail({(layout.routeLeft+layout.routeRight)/2,layout.textBottom+layout.origin.y},
                                  {layout.speaker.x,layout.speaker.y+200},
                                  [&](int l,int t,int r,int b){result.push_back({l,t,r,b});});
    return result;
}
}
