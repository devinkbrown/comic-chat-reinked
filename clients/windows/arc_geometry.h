#pragma once
namespace woodring_geometry {
template<class Sink>
void ScanArcAux(Sink *dc, DPOINT& A, DPOINT& C, POINT& center, double radius, double angle) {
	DPOINT B;
	POINT bcps[3];
	double s = cos(angle/2);
	double tau = 4*s / (3*(s + 1));

	double divisor = (A.x*C.y - A.y*C.x) / (radius*radius);
	B.x = (C.y - A.y) / divisor;
	B.y = (A.x - C.x) / divisor;

	DPOINT tauTimesB = point_scalmult(tau, B);

	// note: base calculations assume that beziers are being placed around (0, 0).
	//		 The addition of center to the beziers offsets this.

	bcps[0].x = ROUND((1-tau)*A.x + tauTimesB.x) + center.x;
	bcps[0].y = ROUND((1-tau)*A.y + tauTimesB.y) + center.y;
	bcps[1].x = ROUND((1-tau)*C.x + tauTimesB.x) + center.x;
	bcps[1].y = ROUND((1-tau)*C.y + tauTimesB.y) + center.y;
	bcps[2] = point_add(dpoint_to_point(C), center);
	dc->PolyBezierTo(bcps, 3);
}

constexpr double arcStep = PI / 2;

template<class Sink>
void ScanArc(Sink *dc, POINT& absCenter, POINT& start, POINT& end, BOOL ccw = TRUE) {
	DPOINT A = point_to_dpoint(point_sub(start, absCenter));
	DPOINT FinalC = point_to_dpoint(point_sub(end, absCenter));
	DPOINT C;
	double radius = point_magn(A);
	double trueAngle = angle_between_vecs(FinalC, A);
	if (ccw) trueAngle = -trueAngle;
	if (trueAngle <= 0) trueAngle += 2*PI;  // put trueAngle in [0, 2PI) range
	double nextEnd = vector_to_angle(A);
	double step = ccw ? arcStep : -arcStep;
	BOOL doExit = FALSE;

	while (TRUE) {
		if (trueAngle > arcStep) {
			nextEnd += step;
			C = point_scalmult(radius, angle_to_vector(nextEnd));
		} else {
			doExit = TRUE;
			C = FinalC;
			step = trueAngle;
		}
		ScanArcAux(dc, A, C, absCenter, radius, step);
		if (doExit) break;
		A = C;
		trueAngle -= arcStep;
	}
}
	
// Positive altitude bows the arc to the right of the vector from start to end.
// Assumes that current point is start.
template<class Sink>
void DrawArc2(Sink *dc, POINT& start, POINT& end, int altitude) {
	POINT mid, endToMid, midToCenter, absCenter;
	double endToMidDist, radius, midToCenterDist;

	if (altitude < 1 && altitude > -1) {
		dc->LineTo(end);
		return;
	}

	mid = point_scalmult(0.5, point_add(start, end));	// midway between centers
	endToMid = point_sub(mid, end);						// vector from end to mid
	endToMidDist = point_magn(endToMid);
	radius = (endToMidDist*endToMidDist + double(altitude)*altitude)/(2.0*altitude);
	midToCenterDist = radius - altitude;	// note: radius, altitude, midToCenterDist are signed

	ASSERT(fabs(radius) >= fabs(endToMidDist));			// otherwise no circle meets the criteria

	midToCenter.x = endToMid.y;
	midToCenter.y = -endToMid.x;

	midToCenter = point_scalmult(midToCenterDist / point_magn(midToCenter), midToCenter);

	// translate vector quantities to absolute coordinates
	absCenter = point_add(point_add(end, endToMid), midToCenter);

	ScanArc(dc, absCenter, start, end, (altitude > 0));
}

}
