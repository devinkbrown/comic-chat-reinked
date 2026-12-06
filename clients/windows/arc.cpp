#include "stdafx.h"

#include "traj.h"
#include "vector2d.h"
#include <math.h>

#include "arc_geometry.h"
void DrawArc2(CDC *dc, POINT& start, POINT& end, int altitude) {
    woodring_geometry::DrawArc2(dc, start, end, altitude);
}

#include "woodring_dash.h"
void DashArc2(DASHINFO &d,POINT& start,POINT& end,int altitude) {
    woodring_geometry::dashArc(d,start,end,altitude);
}
