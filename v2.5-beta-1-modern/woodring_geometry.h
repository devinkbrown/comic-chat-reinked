#pragma once
// Original Woodring normal balloon contours and tail routing from balloon.cpp.
// Include after the original spline and vector types. All distances are TWIPS.
namespace woodring_geometry {
struct Line { int left, width; };
struct Metrics { int lineHeight, baseAdd, topOffset; };
struct Tail { POINT left, tip, right; int altitude; };
struct RANGE { int start, end, x, y; };
inline constexpr int thresh1 = -70, thresh2 = 70, xborder = 100, yborder = 40, topborder = -20;
inline constexpr int hwaveheight = 70, vwaveheight = 70, hwaveinterval = 300, vwaveinterval = 300;
inline constexpr int smalldelta = 150, largedelta = 350, mintailheight = 100;

inline void GetFilters(std::span<const Line> lines, RANGE l[], RANGE r[], int& nL, int& nR)
{
	nL = 0;
	nR = 0;
	l[nL].x = lines[0].left;
	r[nR].x = lines[0].left + lines[0].width;
	l[nL].start = r[nR].start = 0;

	for (int i = 1; i < static_cast<int>(lines.size()); i++) {
		int thisLeft = lines[i].left;
		int thisRight = lines[i].left + lines[i].width;
		int leftDelta = thisLeft - l[nL].x;
		int rightDelta = thisRight - r[nR].x;
		if (leftDelta <= thresh1) {  // Extends dramatically to left
			l[nL].end = i-1;
			l[++nL].start = i;
			l[nL].x = thisLeft;
		} else if (leftDelta <= 0) {	// Extends marginally to left
			l[nL].x = thisLeft;
		} else if (leftDelta >= thresh2) {	// Indents dramatically to right
			// check following line
			int nextLeft = (i+1 < static_cast<int>(lines.size())) ? lines[i+1].left : thisLeft;
			if (nextLeft - l[nL].x >= thresh2) {  // Following line also indents dram. to right
				l[nL].end = i-1;
				l[++nL].start = i;
				l[nL].x = (std::min)(thisLeft, nextLeft);
			}
		}

		if (rightDelta >= -thresh1) { // Extends dramatically to right
			r[nR].end = i-1;
			r[++nR].start = i;
			r[nR].x = thisRight;
		} else if (rightDelta >= 0) {		// Extends marginally to right
			r[nR].x = thisRight;
		} else if (rightDelta <= -thresh2) {  // Indents dramatically to left
			int nextRight = (i+1 < static_cast<int>(lines.size())) ? lines[i+1].left + lines[i+1].width : thisRight;
			if (nextRight - r[nR].x <= -thresh2) { // Following line also indents dram. to left
				r[nR].end = i-1;
				r[++nR].start = i;
				r[nR].x = (std::max)(thisRight, nextRight);
			}
		}
	} // end for

	l[nL++].end = r[nR++].end = static_cast<int>(lines.size())-1;
}


inline int PermuteFilters(Metrics font, RANGE lFilters[], RANGE rFilters[], int nLFilters, int nRFilters)
{
	int baseY = 0;
	int lastX = LARGEINTEGER;
	for (int i = 0; i < nLFilters; i++) {
		lFilters[i].x -= xborder;
		if (i == 0)
			lFilters[i].y = baseY + topborder + yborder + font.topOffset;
		else if (lFilters[i].x < lastX)
			lFilters[i].y = baseY + yborder;
		else lFilters[i].y = baseY - yborder - font.baseAdd; // since font is offset vertically
		baseY -= (lFilters[i].end - lFilters[i].start + 1) * font.lineHeight;
		lastX = lFilters[i].x;
	}
	
	baseY = 0;
	lastX = -LARGEINTEGER;
	for (int i = 0; i < nRFilters; i++) {
		rFilters[i].x += xborder;
		if (i == 0)
			rFilters[i].y = baseY + topborder + yborder + font.topOffset;
		else if (rFilters[i].x > lastX)
			rFilters[i].y = baseY + yborder;
		else rFilters[i].y = baseY - yborder - font.baseAdd;
		baseY -= (rFilters[i].end - rFilters[i].start + 1) * font.lineHeight;
		lastX = rFilters[i].x;
	}
	return baseY - topborder - yborder - font.baseAdd;
}


inline void AddWavies(POINT pt1, POINT pt2, std::vector<POINT>& pts, int waveDiam, int interval)
{
	double dist = point_dist(pt1, pt2);
	double nWaves = dist / interval;
	if (nWaves < 2) return;
	int iWaves = (int) nWaves;
	double waveLen = dist / iWaves;
	DPOINT unitVec = point_scalmult(1.0 / dist, point_sub(point_to_dpoint(pt2), point_to_dpoint(pt1)));
	POINT incVec = dpoint_to_point(point_scalmult(waveLen, unitVec));
	DPOINT normalVec;
	normalVec.x = unitVec.y;
	normalVec.y = -unitVec.x;
	POINT extraVec = dpoint_to_point(point_scalmult((double) waveDiam, normalVec));
	POINT thisBase = pt1;
	for (int i = 0; i < iWaves-1; i++) { // - 2 since we only add wavies if dist > 2 intervals
		thisBase = point_add(thisBase, incVec);
		if (!(i&0x1)) pts.push_back(point_add(thisBase, extraVec));
		else pts.push_back(thisBase);
	}
}


// CBWoodringThink::Draw in panel TWIPS. The original vector helpers provide
// the GDI rounding convention even for tails sloping to the left.
template<class Ellipse>
void thoughtTail(POINT entry, POINT tail, Ellipse ellipse) {
    constexpr int height=150, gap=100, endWidth=400;
    const int delta=entry.y-tail.y;
    const int count=(delta+gap)/(height+gap);
    if (count<=0) return;
    const int spacing=count>1 ? (delta-height*count)/(count-1) : 0;
    const auto direction=point_norm(point_to_dpoint(point_sub(entry,tail)));
    POINT center=point_add(tail,dpoint_to_point(point_scalmult(height/2.,direction)));
    const auto step=dpoint_to_point(point_scalmult(double(height+spacing),direction));
    const int widen=count>1 ? (endWidth-height)/(2*(count-1)) : 0;
    for (int i=0;i<count;++i) {
        ellipse(center.x-height/2-i*widen,center.y+height/2,center.x+height/2+i*widen,center.y-height/2);
        center=point_add(center,step);
    }
}

inline CSpline* create(std::span<const Line> lines, Metrics font)
{
	std::vector<RANGE> lFilters(lines.size()), rFilters(lines.size());
	std::vector<POINT> pts;
	POINT nextPoint, thisPoint;
	int nLFilters, nRFilters, finalY, lastY;

	GetFilters(lines, lFilters.data(), rFilters.data(), nLFilters, nRFilters);
	lastY = finalY = PermuteFilters(font, lFilters.data(), rFilters.data(), nLFilters, nRFilters);
	// fill pts vector w/ corners of tightly-binding text box
	for (int i = 0; i < nLFilters; i++) {
		thisPoint.x = nextPoint.x = lFilters[i].x;
		thisPoint.y = lFilters[i].y;
		if (i > 0) AddWavies(pts.back(), thisPoint, pts, hwaveheight, hwaveinterval);
		pts.push_back(thisPoint);
		nextPoint.y = (i == nLFilters-1) ? finalY : lFilters[i+1].y;
		AddWavies(pts.back(), nextPoint, pts, vwaveheight, vwaveinterval);
		pts.push_back(nextPoint);
	}

	for (int i = nRFilters-1; i >= 0; i--) {
		thisPoint.x = nextPoint.x = rFilters[i].x;
		thisPoint.y = lastY;
		AddWavies(pts.back(), thisPoint, pts, hwaveheight, hwaveinterval);
		pts.push_back(thisPoint);
		nextPoint.x = thisPoint.x;
		lastY = nextPoint.y = rFilters[i].y;
		AddWavies(pts.back(), nextPoint, pts, vwaveheight, vwaveinterval);
		pts.push_back(nextPoint);
	}

	AddWavies(pts.back(), pts[0], pts, hwaveheight, hwaveinterval);

	return new CBeta(pts.data(), static_cast<int>(pts.size()), TRUE);
}

inline void BreakSpline(CSpline *spline, int x, int y, double oFactor)
{
	POINT left, leftNearest, rightNearest;
	int leftKnotIndex, rightKnotIndex;
	int nCps = spline->nCps;

	int gapwidth = (int) ((80 + 0 /*(int)(randfloat() * 15)*/) * oFactor);
	left.x = x - gapwidth;
	left.y = y;

	leftNearest = spline->ClosestPoint(left, &leftKnotIndex);
	rightNearest = spline->WalkHorizontalDistance(leftNearest, leftKnotIndex, leftNearest.x + 2*gapwidth, rightKnotIndex);

	POINT *newCps = (POINT *) malloc ((nCps + 2) * sizeof(POINT));

	newCps[0] = rightNearest;
	for (int i = 1; i <= nCps; i++)
		newCps[i] = spline->cps[(rightKnotIndex+i-2+nCps)%nCps];
	int nCpsNew = nCps + 2 - (rightKnotIndex - leftKnotIndex + nCps)%nCps;
	newCps[nCpsNew-1] = leftNearest;

	free(spline->cps);
	spline->cps = newCps;
	spline->nCps = nCpsNew;
	free(spline->bezpts);
	spline->bezpts = NULL;
	spline->closed = FALSE;
	spline->ComputeBezpts();
}


inline Tail addArrow(CSpline* spline, Line lastLine, int textBottom, int cloudBottom,
              int routeLeft, int routeRight, POINT origin, POINT speaker) {
	POINT left, right, bottom, bottom2, top2;


	bottom2.x = speaker.x;
	bottom2.y = speaker.y + 200;

	bottom.x = bottom2.x - origin.x;		// bottom is in balloon's coord system
	bottom.y = bottom2.y - origin.y;

	// for now, choose middle of routeRgn as hook break entry
	int xbreak = ((routeLeft + routeRight) / 2) - origin.x;
	int bottomStart = lastLine.left;
	int bottomEnd = bottomStart + lastLine.width;

	if (xbreak < bottomStart && bottomStart + origin.x < routeRight - largedelta)
		xbreak = bottomStart + smalldelta;
	else if (xbreak > bottomEnd && bottomEnd + origin.x > routeLeft + largedelta)
		xbreak = bottomEnd - smalldelta;

	top2.x = xbreak + origin.x;
	top2.y = cloudBottom;

	if (top2.y - bottom2.y < mintailheight)	 {	// ensure tail is minimum height
		bottom2.y = top2.y - mintailheight;
		bottom.y = bottom2.y - origin.y;
	}

	double ang = vector_to_angle(point_sub(top2, bottom2));

	// if angle is too great, bring xbreak closer to char (limit angle to 45 degrees)
	if (fabs(ang) - PI/2.0 > PI/4.0) {
		if (ang > 3*PI/4.0)
			ang = 3*PI/4.0;
		else ang = PI/4.0;
		int heightDelta = top2.y - bottom2.y;
		xbreak = (int)(cos(ang) * heightDelta + bottom2.x - origin.x);
	}

	double oFactor = 1.0; // 1.0 / cos(ang - PI/2.0);

	BreakSpline(spline, xbreak, textBottom, oFactor);

	left = spline->cps[spline->nCps - 1];
	right = spline->cps[0];
	top2.y = (left.y + right.y) / 2 + origin.y;
	top2.x = (left.x + right.x) / 2 + origin.x;

	int tailLen = (int) point_dist(top2, bottom2);
	int alt = (int) (.05 * tailLen);
	int sign = bottom.x > left.x ? 1 : -1;
	return {left, bottom, right, sign * alt};
}
}
