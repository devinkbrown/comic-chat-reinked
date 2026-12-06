#include "stdafx.h"

#include "traj.h"
#include "vector2d.h"

int dashArray[] = {100, 100};


#include "woodring_dash.h"
void DashSeg(POINT &point,DASHINFO &d) { woodring_geometry::dashSeg(point,d); }

CTraj::~CTraj() {
	POSITION pos = m_segs.GetHeadPosition();
	while (pos) {
		CSeg *seg = (CSeg *) m_segs.GetNext(pos);
		delete seg;
	}
}


void CTraj::Draw(CDC *dc) {
	BOOL firstSeg = TRUE;

	dc->BeginPath();
	POSITION pos = m_segs.GetHeadPosition();
	while (pos) {
		CSeg *seg = (CSeg *) m_segs.GetNext(pos);
		if (firstSeg) {
			dc->MoveTo(seg->SegLo());
			firstSeg = FALSE;
		}
		seg->Draw(dc);
	}
	if (m_closed) dc->CloseFigure();
	dc->EndPath();
}


void CTraj::Dash(CDC *dc) {
	BOOL firstSeg = TRUE;
	DASHINFO d;

	POSITION pos = m_segs.GetHeadPosition();
	while (pos) {
		CSeg *seg = (CSeg *) m_segs.GetNext(pos);
		if (firstSeg) {
			d.lastPoint = seg->SegLo();
			dc->MoveTo(d.lastPoint);
			firstSeg = FALSE;
			d.inDash = TRUE;
			d.partialDist = 0;
			d.arrayIndex = 0;
			d.dc = dc;
			d.nIndices = 2;
			d.dashArray = dashArray;
		}
		seg->Dash(d);
	}
}


void CLine::Draw(CDC *dc)
{
	dc->LineTo(m_hi);
}


void CLine::Dash(DASHINFO &d)
{
	DashSeg(m_hi, d);
}


void CArc::Draw(CDC *dc) {
	void DrawArc2(CDC *, POINT&, POINT&, int);
	DrawArc2(dc, m_lo, m_hi, m_altitude);
}


void CArc::Dash(DASHINFO &d) {
	void DashArc2(DASHINFO &, POINT&, POINT&, int);
	DashArc2(d, m_lo, m_hi, m_altitude);
}
