#pragma once

#include <algorithm>
#include <span>

namespace classic_panel {

// CUnitPanelPage::AddStarsAux leaves the first slot for the local user.
// A full list can still accept a higher-ranked entry before its last slot.
template<class Outranks>
int starInsertion(bool self, int count, int maxStars, Outranks outranks) {
    if (self) return 0;
    for (int i=1; i<count; ++i) if (outranks(i)) return i;
    return count<=maxStars ? count : -1;
}
inline bool outranksStar(bool departed,int sends,bool otherDeparted,int otherSends) {
    return (!departed && otherDeparted) || (departed==otherDeparted && sends>otherSends);
}
struct CastRows { int height, firstTop, capacity; };
inline CastRows castRows(int panelHeight,int belowLabel,int lineHeight) {
    const int rowHeight=(std::max)(500,lineHeight);
    const int top=belowLabel+300*panelHeight/4860;
    return {rowHeight,top,(panelHeight-top)/rowHeight};
}
inline int castLeft(int width,int longestName) {
    return (std::max)(0,(width-longestName-500-100)/2);
}
// UpdateTitleFonts uses signed LOGFONT heights (negative for em size).
inline int titleFontHeight(int width,int base,int balloon,bool title) {
    const float reduction=static_cast<float>(width)/4860;
    return (std::min)(static_cast<int>(base*reduction),title ? static_cast<int>(1.2*balloon) : balloon);
}
struct PrintGrid {
    int columns, rows, left, top;
    int pageCount(int panels) const {
        if (columns<=0 || rows<=0 || panels<=0) return 0;
        return 1+(panels-1)/(columns*rows);
    }
};
// PageSizeInPanels / PreparePrintDC. Coordinates here increase downwards.
inline PrintGrid printGrid(int width,int height,int panelWidth,int panelHeight,int xGap,int yGap) {
    const int cols=(width+xGap)/(panelWidth+yGap);
    const int rows=(height+yGap)/(panelHeight+yGap);
    return {cols,rows,(width-cols*panelWidth-(cols-1)*xGap)/2,
                      (height-rows*panelHeight-(rows-1)*yGap)/2};
}

inline int rounded(double value) {
    return static_cast<int>(value > 0 ? value + 0.5 : value - 0.5);
}

// CPageView::GetProspectivePanelWidth after converting the viewport to TWIPS.
inline int pageCell(int viewWidth,int viewHeight,int columns,int xGap,int yGap) {
    const int width=(viewWidth+xGap*(1-columns))/columns;
    if (width<=0) return 0;
    const int rows=(std::max)(1,(viewHeight+yGap+width+yGap-1)/(width+yGap));
    return (std::min)(width,(viewHeight+yGap*(1-rows))/rows);
}
inline int continuationLines(int height,int lineHeight) { return (height-400)/lineHeight; }

struct Rect { int left, top, right, bottom; };

// CUnitPanel::GetCloudEstimate, GetInterveningBBox and the normal-balloon
// route allowances. Coordinates use positive-up panel TWIPS.
struct Span { int left, right; };

template<class LowestBottom, class WidestWord, class Random>
Span estimateCloud(Rect free, int textLength, int area, int arrow, bool box,
                   LowestBottom lowestBottom, WidestWord widestWord, Random random) {
    const int maxWidth = free.right-free.left;
    int goal = textLength;
    if (textLength > 500) {
        const int height = lowestBottom()-free.bottom+100;
        const int minWidth = (std::max)(area/(std::max)(1,height), widestWord());
        goal = minWidth + static_cast<int>(random()*(maxWidth-minWidth));
    }
    goal = (std::min)((std::min)(goal+200,maxWidth),textLength+200);
    int x = free.left;
    if (!box) {
        x = arrow-goal + static_cast<int>(random()*goal);
        x = (std::max)(x,free.left);
        if (x+goal > free.right) x = free.right-goal;
    }
    return {x,x+goal};
}

inline Span routeAllowance(int arrow, Span route, int otherArrow) {
    if (otherArrow > arrow) return {(std::max)(arrow,route.left+300),100000000};
    return {-100000000,(std::min)(arrow,route.right-300)};
}
inline Span excludeRoute(int arrow, Span route, int otherArrow, Span used) {
    if (otherArrow > arrow) route.right = (std::min)(route.right,used.left);
    else route.left = (std::max)(route.left,used.right);
    return route;
}

template<class Allowance, class Cloud>
Rect interveningBox(Rect free, Span estimate, int previous, Allowance allowance, Cloud cloud) {
    int left = free.left, right = free.right;
    for (int i=0; i<previous; ++i) {
        const auto available = allowance(i);
        left=(std::max)(left,available.left);
        right=(std::min)(right,available.right);
    }
    if (left > estimate.left || right < estimate.right) {
        if (right-left >= estimate.right-estimate.left) {
            const int shift = left > estimate.left ? left-estimate.left : right-estimate.right;
            estimate.left+=shift;
            estimate.right+=shift;
        } else {
            estimate={left,right};
        }
    }
    int top = free.top;
    for (int i=0; i<previous; ++i) {
        const auto shape=cloud(i);
        // Dock() shifts the preceding cloud upwards by TOPBORDER+YBORDER+HWAVEHEIGHT.
        top=(std::min)(top,shape.right < estimate.left ? shape.top : shape.bottom+90);
    }
    return {estimate.left,top,estimate.right,free.bottom};
}

struct Body {
    int width, height, normalHeight, headHeight, arrowPixel;
    int x{}, top{}, arrow{};
    double arrowRatio{};
};

// CUnitPanel::LayoutAvatars in the original panel's upward-positive coordinates.
struct Camera { int fixedY; double zoom; bool reduced; };

template<class ZoomEnabled>
Camera layoutBodies(std::span<Body> bodies, int panelWidth, int panelHeight, ZoomEnabled zoomEnabled) {
    const int maxHeight = static_cast<int>(panelHeight / 1.9);
    int maxNormal = 1;
    for (const auto& body : bodies) maxNormal = (std::max)(maxNormal, body.normalHeight);
    int total = 0, maxHead = 0;
    for (auto& body : bodies) {
        const int height = rounded(maxHeight * (static_cast<float>(body.normalHeight) / maxNormal));
        const float scale = static_cast<float>(height) / body.height;
        body.arrowRatio = static_cast<double>(body.arrowPixel) / body.width;
        body.width = rounded(scale * body.width);
        body.height = height;
        body.top = -panelHeight + height;
        body.headHeight = rounded(scale * body.headHeight);
        maxHead = (std::max)(maxHead, body.headHeight);
        total += body.width;
    }
    const bool reduced = total > panelWidth;
    double zoom = 1.0;
    if (reduced) {
        const float scale = static_cast<float>(panelWidth) / total;
        total = 0;
        for (auto& body : bodies) {
            body.height = rounded(body.height * scale);
            body.width = rounded(body.width * scale);
            body.top = -panelHeight + body.height;
            total += body.width;
        }
    } else if (total && maxHead && zoomEnabled()) {
        // Keep close-ups subtle so characters' torsos, arms and gestures stay framed.
        constexpr double maxCloseUpZoom = 1.25;
        zoom = (std::min)({static_cast<double>(panelWidth) / total, maxHeight / (maxHead * 1.2), maxCloseUpZoom});
        if (zoom < 1.1) zoom = 1.0;
        total = 0;
        for (auto& body : bodies) {
            body.height = rounded(body.height * zoom);
            body.width = rounded(body.width * zoom);
            total += body.width;
        }
    }
    const int margin = (panelWidth - total) / (static_cast<int>(bodies.size()) + 1);
    int x = margin;
    for (auto& body : bodies) {
        body.x = x;
        body.arrow = x + rounded(body.arrowRatio * body.width);
        x += body.width + margin;
    }
    return {-panelHeight + maxHeight, zoom, reduced};
}

template<class SpeakerPresent>
inline bool startsNewPanel(int elements, int panelsIncludingTitle, SpeakerPresent speakerPresent) {
    return elements >= 5 || panelsIncludingTitle < 2 || speakerPresent();
}

struct Parts { Rect full, head, torso; };
struct Dimensions { int width, height; };

// CBodySingle::GetBodyBox bottom-aligns and truncates its scaled dimensions.
// Every character stands the full height of its slot, whatever its pose: a
// wide pose (an arm out, a wave) may spill sideways to this multiple of the
// slot's width before it is shrunk. The 1996 client fitted the pose inside
// the slot, so wide poses made a character shorter than the rest.
constexpr double sideSpill = 1.25;

inline double fullHeightScale(double width, double height, double artWidth, double artHeight) {
    return (std::min)(height / artHeight, sideSpill * width / artWidth);
}

inline Rect bodyBox(Dimensions art, Rect target) {
    const int width = target.right - target.left;
    const int sign = target.bottom > target.top ? 1 : -1;
    const int height = sign * (target.bottom - target.top);
    const double scale = fullHeightScale(width, height, art.width, art.height);
    const int fullWidth = int(scale * art.width);
    const int fullHeight = int(scale * art.height);
    const int x = target.left + (width-fullWidth)/2, y = target.top + height-fullHeight;
    return {x, y, x+fullWidth, y+sign*fullHeight};
}

inline Rect registeredBounds(Dimensions head, Dimensions torso, int offsetX, int offsetY) {
    return {(std::min)(0, offsetX), (std::min)(0, offsetY),
            (std::max)(torso.width, offsetX + head.width), (std::max)(torso.height, offsetY + head.height)};
}

// CBodyDouble::GetBodyBox. The positive and negative mapping modes and its
// one-unit stretch increments are part of the original drawing behavior.
inline Parts bodyBox(Dimensions head, Dimensions torso, int offsetX, int offsetY, Rect target) {
    const Rect bits = registeredBounds(head, torso, offsetX, offsetY);
    const int width = target.right - target.left;
    const int sign = target.bottom > target.top ? 1 : -1;
    const int height = sign * (target.bottom - target.top);
    const int bw = bits.right - bits.left, bh = bits.bottom - bits.top;
    const double scale = fullHeightScale(width, height, bw, bh);
    const int fw = rounded(scale * bw), fh = rounded(scale * bh);
    Parts out{};
    auto& full = out.full;
    full.left = target.left + (width - fw) / 2;
    full.top = target.top + height - fh;
    full.right = full.left + fw;
    full.bottom = full.top + sign * fh;
    out.head.left = full.left + rounded((offsetX - bits.left) * scale);
    out.head.top = full.top + rounded((offsetY - bits.top) * scale);
    out.head.right = out.head.left + rounded(head.width * scale) + 1;
    out.head.bottom = out.head.top + sign * (rounded(head.height * scale) + 1);
    out.torso.left = full.left + rounded(-bits.left * scale);
    out.torso.top = full.top + sign * rounded(-bits.top * scale);
    out.torso.right = out.torso.left + rounded(torso.width * scale) + 1;
    out.torso.bottom = out.torso.top + sign * (rounded(torso.height * scale) + 1);
    return out;
}

} // namespace classic_panel
