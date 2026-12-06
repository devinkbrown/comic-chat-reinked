#pragma once
namespace woodring_geometry {
// To be fast(er), uses manhattan distance rather than euclidean distance.  Good 'nuff.
template<class State>
void dashSeg(POINT thisPoint, State &d) {
	int nextDist;
	int distLimit = d.dashArray[d.arrayIndex];
	while (TRUE) {
		nextDist = manhattan_dist(d.lastPoint, thisPoint);
		if (nextDist + d.partialDist < d.dashArray[d.arrayIndex]) break;   // remainder of seg completely in or out of a dash;
		// this seg straddled by a dash
		POINT deltaVec = point_sub(thisPoint, d.lastPoint);
		DPOINT deltaVecN;
		deltaVecN.x = (double) deltaVec.x / nextDist;
		deltaVecN.y = (double) deltaVec.y / nextDist;
		POINT interpedPoint = point_add(d.lastPoint, dpoint_to_point(point_scalmult((double)distLimit - d.partialDist, deltaVecN)));
		if (d.inDash) (d.dc)->LineTo(interpedPoint);
		else (d.dc)->MoveTo(interpedPoint);
		d.lastPoint = interpedPoint;
		d.inDash = !(d.inDash);
		d.partialDist = 0;
		d.arrayIndex = (d.arrayIndex + 1) % d.nIndices;
		distLimit = d.dashArray[d.arrayIndex];
	}
	d.partialDist += nextDist;							// remainder of seg completely in or out of dash
	if (d.inDash) (d.dc)->LineTo(thisPoint);
	d.lastPoint = thisPoint;
}


// like DrawArc2, but creates arc-formed dashes
template<class State>
void dashArc(State &d, POINT& start, POINT& end, int altitude) {
	constexpr double sampleStep=.02;
	POINT mid, endToMid, midToCenter, absCenter;
	double endToMidDist, radius, midToCenterDist;

	if (altitude < 1 && altitude > -1) {
		dashSeg(end, d);								// *** just dash the arc as a straight seg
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

	// here begin the major differences w.r.t. DrawArc2
	int ccw = (altitude > 0);

	// Now this code is borrowed from ScanArc... (A little modified)
	DPOINT A = point_to_dpoint(point_sub(start, absCenter));
	DPOINT FinalC = point_to_dpoint(point_sub(end, absCenter));
	DPOINT C;
	double trueAngle = angle_between_vecs(FinalC, A);
	if (ccw) trueAngle = -trueAngle;
	if (trueAngle <= 0) trueAngle += 2*PI;  // put trueAngle in [0, 2PI) range
	double nextEnd = vector_to_angle(A);
	double step = ccw ? sampleStep : -sampleStep;
	radius = fabs(radius);				   // radius was signed
	BOOL doExit = FALSE;

	while (TRUE) {
		if (trueAngle > sampleStep) {
			nextEnd += step;
			C = point_scalmult(radius, angle_to_vector(nextEnd));
		} else {
			doExit = TRUE;
			C = FinalC;
			step = trueAngle;
		}
		POINT M = point_add(dpoint_to_point(C), absCenter);
		dashSeg(M, d);
		if (doExit) break;
		A = C;
		trueAngle -= sampleStep;
	}
}


}
