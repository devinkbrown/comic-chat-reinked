#include "panel_geometry.h"
#include "panel_order.h"
#include "stdafx.h"
#include "chat.h"
#include "userinfo.h"
#include "chatprot.h"
#include "binddoc.h"
#include "chatdoc.h"
#include "traj.h"
#include "spline.h"
#include "bbox.h"
#include "pe.h"
#include "dib.h"
#include "avatar.h"
#include "balloon.h"
#include "backdrop.h"
#include "pageview.h"
#include "panel.h"
#include "ui.h"
#include "vector2d.h"
#include "format.h"
#include "protsupp.h"
#include <stdlib.h>
#include <math.h>

extern CChatApp theApp;
extern BOOL		g_bNewedPanel;
extern CBody	*GetBodyCamBody();
extern BOOL		printBMP;

IMPLEMENT_DYNAMIC(CDamage, CObject);

#define INFOMARGIN			10
#define MAXINFOTEXTHEIGHT	.5		// as a percentage of pane
#define YOFFSET				300
#define DELTA				320
#define BR_SPEAKER			0
#define BR_IMPORTANT		1
#define BR_GOODIDEA			2
#define BR_OK				3
#define MAXBDYPERFRAME		20
#define MINHOOKHEIGHT		100
#define ICONSIZE			500
#define ICONSPACE			100
#define BELOWSTARRING		300
#define ROWHEIGHT			500
#define bZoomIn				TRUE					// FALSE for SIG PIX

COLORREF	clrs[] = { RGB(80, 80, 80), RGB(130, 130, 130), RGB(160, 160, 160), RGB(240, 240, 240), RGB(255, 255, 255)};
CDC*		pnlDC = NULL;		// For debugging purposes only

double	randfloat();
BOOL	bbox_overlap (RECT *bbox1, RECT *bbox2);
BOOL	Establishing();
void	PrintBMP();

int		CUnitPanelPage::m_panelsPerRow		= 2;
int		CUnitPanelPage::m_printPanelsPerRow	= 0;  // set in CPage::PreparePrintDC
int		CUnitPanelPage::m_panelsPerColumn	= -1; // negative value means no limit (page never ends)
int		CUnitPanelPage::m_unitWidth			= MINUNITPANELWIDTH-1;  // triggers a resize if not overridden
int		CUnitPanelPage::m_unitHeight		= MINUNITPANELHEIGHT-1;
int		CUnitPanelPage::m_hInterstice		= 144;
int		CUnitPanelPage::m_vInterstice		= 144;

int		CUnitPanel::m_borderWidth			= 60;	  // I hope these initialize in order!
CPen	CUnitPanel::m_borderPen(PS_SOLID, 2 * CUnitPanel::m_borderWidth, RGB(0,0,0));

class CBodyRecord
{
public:
	CBody*		m_body;
	CPtrList	m_lookAts;
	UCHAR		m_priority;
};


void DrawPoint(CDC *dc, POINT p, int delta)
{
	// Draw a simple plus sign at p
	dc->MoveTo(p.x, p.y - delta);
	dc->LineTo(p.x, p.y + delta);
	dc->MoveTo(p.x - delta, p.y);
	dc->LineTo(p.x + delta, p.y);
}


void DrawSpline(CDC *dc, RECT *rect)
{
	CPoint pt1(rect->left + DELTA, rect->bottom + DELTA);
	CPoint pt2(pt1.x, pt1.y + YOFFSET);
	CPoint pt3(rect->left + 2*DELTA, rect->bottom + 2*DELTA);
	CPoint pt4(pt3.x, pt3.y + YOFFSET);
	CPoint pt5(rect->left + 3*DELTA, rect->bottom + 3*DELTA);
	CPoint pt6(pt5.x, pt5.y + YOFFSET);

 #if 0
	POINT pts[6];
	pts[0] = pt1;
	pts[1] = pt2;
	pts[2] = pt3;
	pts[3] = pt4;
	pts[4] = pt5;
	pts[5] = pt6;

	for (int i = 0; i < 6; i++) {
		 DrawPoint(dc, pts[i]);
	}
	CBeta card(pts, 6);
	dc->PolyBezier(card.bezpts, card.BezierCount());
#endif
}


void DrawRoutes(CDC *dc, CPanel *panel)
{
	int i = 0;
	POSITION pos = panel->m_elements.GetTailPosition();
	while (pos != NULL)
	{
		CBalloon *b = (CBalloon *) panel->m_elements.GetPrev(pos);
		RECT r;
		r.left = b->m_routeRgn.Left;
		r.right = b->m_routeRgn.Right;
		r.top = 0;
		r.bottom = -CUnitPanelPage::m_unitHeight;
		dc->FillSolidRect(&r, clrs[i]);
		i = (i+1) % sizeof(clrs);
	}
}


void RandEmotion(CEmotion &e)
{
	e.m_intensity = (float) randfloat();
	e.m_emotion = (float)((randfloat() * 2.0 - 1.0) * PI);
}


int GetIndex(const CPtrList &list, void *member)
{
	int index = 0;
	POSITION pos = list.GetHeadPosition();
	while (pos)
	{
		const void *foo = list.GetNext(pos);
		if (member == foo)
			return index;
		index++;
	}
	return -1;
}


void ForceFitBalloon(CBalloon *pBalloon, RECT &rcFreeRect, char **pszRest, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest)
{
	ASSERT(pBalloon);
	ASSERT(pszURLStartInRest);
	ASSERT(pszRest);
	ASSERT(pprgdwRestFormatting);

	pBalloon->SetBBox(rcFreeRect.left, rcFreeRect.bottom, rcFreeRect.right, rcFreeRect.top);
	*pszRest = pBalloon->SplitHeight(rcFreeRect.top - rcFreeRect.bottom, pprgdwRestFormatting, pszURLStartInRest);  // need a fudge factor?
	if (pBalloon->m_bbox.Top > -250)
		pBalloon->DockAtTop(rcFreeRect.top);
}


BOOL GetInterveningBBox(CBalloon *balloons[], int index, RECT &freeRect, RECT &irect) {
    const int arrow=balloons[index]->m_speaker->m_arrowX;
    const auto result=classic_panel::interveningBox(
        {freeRect.left,freeRect.top,freeRect.right,freeRect.bottom}, {irect.left,irect.right}, index,
        [&](int i) {
            classic_panel::Span limits;
            balloons[i]->QueryRouteRgn(arrow,limits.left,limits.right);
            return limits;
        },
        [&](int i) {
            RECT cloud;
            balloons[i]->GetCloudBBox(&cloud);
            return classic_panel::Rect{cloud.left,cloud.top,cloud.right,cloud.bottom};
        });
    irect={result.left,result.top,result.right,result.bottom};
    return TRUE;
}

int LowestPreviousBottom(CBalloon *balloons[], int index, int lowY)
{
	for (int i = 0; i < index; i++)
		lowY = min(lowY, balloons[i]->m_bbox.Bottom);
	return lowY;
}


BOOL NoneToLeft(CBalloon *balloons[], int nb, int index)
{
	if (index >= nb-1)
		return TRUE;
	
	int thisToLeft = balloons[index]->m_speaker->m_bbox.Left;
	
	for (int i = index+1; i < nb; i++)
	{
		if (balloons[i]->m_speaker->m_bbox.Left < thisToLeft)
			return FALSE;
	}

	return TRUE;
}


void AssignRECTToSRECT(RECT &r, SRECT &s)
{
	s.Left = (short) r.left;
	s.Right = (short) r.right;
	s.Bottom = (short) r.bottom;
	s.Top = (short) r.top;
}


void AdjustRouteRgns(CBalloon *balloons[], int index)
{
	// subtract out index's routeRgn from other routeRgns
	int left = balloons[index]->m_routeRgn.Left;
	int right = balloons[index]->m_routeRgn.Right;
	int toX = balloons[index]->m_speaker->m_arrowX;
	
	for (int i = 0; i < index; i++)
		balloons[i]->SetRouteRgn(toX, left, right);
}


void AddTalkTos(CBodyRecord bdys[], int &recCount) {
	int initialCount = recCount;
	for (int i = 0; i < initialCount; i++) {
		CAvatarX *av = GetAvatar(bdys[i].m_body->m_avatarID);
		CUserInfo *pui = (CUserInfo *)(av->m_userInfo);
		// REGISB: 11/13/97 new m_udi in this function
		int nTalkTos = pui->m_udi.m_talkTos.GetUpperBound() + 1;
		for (int j = 0; j < nTalkTos; j++) {
			if (recCount >= 5) return;		// don't add more than 5 people to the panel!!!
			int duplicate = FALSE;
			for (int k = 0; k < recCount; k++) {
				CUserInfo *theirPui = (CUserInfo *)(GetAvatar(bdys[k].m_body->m_avatarID)->m_userInfo);
				if (pui->m_udi.m_talkTos[j] == theirPui) {
					duplicate = TRUE;
					break;
				}
			}
			if (!duplicate) {
				CUserInfo *tst = (CUserInfo *)pui->m_udi.m_talkTos[j];
				CAvatarX *theirAv = GetAvatar(((CUserInfo *)pui->m_udi.m_talkTos[j])->GetAvatarID());
				if (theirAv)
				{
					CEmotion neutral(0.0, 0.0);
					bdys[recCount].m_body = theirAv->GetBodyFromEmotion(neutral);
					bdys[recCount].m_body->m_requested = FALSE;   // talktos not required
					bdys[recCount++].m_priority = BR_GOODIDEA;
				}
				else
				{
					// Originally, there was no code to check for this NULL condition. But this
					// was causing a crash, and we have not been able to find what conditions
					// this crashes under. So I've put this ASSERT in here, so that if we 
					// ASSERT here, we should consider it a bug and check it out.
					ASSERT(FALSE);
				}
			}
//			AddLookAt(av->m_talkTo[j], bdys[i]->m_avatarID, TRUE);
		}
	}
}


void DoGreedyOrdering(CBodyRecord bodies[], int count, CPtrArray& placed) {
    std::vector<classic_panel::Speaker> speakers;
    for (int i=0; i<count; ++i) {
        CBody* body=bodies[i].m_body;
        CAvatarX* avatar=GetAvatar(body->m_avatarID);
        auto* user=static_cast<CUserInfo*>(avatar->m_userInfo);
        classic_panel::Speaker speaker{body->m_avatarID,reinterpret_cast<std::uintptr_t>(user),
            {avatar->m_lastRight,avatar->m_lastLeft,avatar->m_lastDir!=0}};
        for (int j=0; j<user->m_udi.m_talkTos.GetSize(); ++j)
            speaker.addressees.push_back(reinterpret_cast<std::uintptr_t>(user->m_udi.m_talkTos[j]));
        speakers.push_back(std::move(speaker));
    }
    for (int index : classic_panel::orderSpeakers(speakers)) {
        bodies[index].m_body->m_flip=speakers[index].facingLeft;
        placed.Add(bodies+index);
    }
}

BOOL OrderAvatars(CBodyRecord bdys[], int &recCount, CPtrArray &placed)
{
	placed.SetSize(0, 5);
	if (recCount < 5) 
		AddTalkTos(bdys, recCount);
	DoGreedyOrdering(bdys, recCount, placed);
//	DoForcedOrdering(bdys, recCount, placed);

	return TRUE;
}

void UpdateHistoresis(CPtrArray &placed, int nPlaced)
{
	for (int i = 0; i < nPlaced; i++) {
		CBodyRecord *r = (CBodyRecord *)(placed[i]);
		CAvatarX *av = GetAvatar(r->m_body->m_avatarID);
		av->m_lastDir = r->m_body->m_flip;

		if (i > 0)
			av->m_lastRight = ((CBodyRecord *)(placed[i-1]))->m_body->m_avatarID;

		if (i < nPlaced-1)
			av->m_lastLeft = ((CBodyRecord *)(placed[i+1]))->m_body->m_avatarID;
	}
}


// picks a title at random from the resources, and returns a strdup'ed char *.
//  Random titles begin at IDS_TITLE1, and continue until a "" is reached, or
//  a non-existent resource is reached (whichever comes first)
char *GetRandomTitle()
{
	CString strTitle;
	static int nTitles = -1;
	if (nTitles == -1) {   // get title count (only need to do this first time)
		UINT titleID = IDS_TITLE1;
		while (TRUE) {
			if (!strTitle.LoadString(titleID) || strTitle.IsEmpty()) break;
			else titleID++;
		}
		nTitles = titleID - IDS_TITLE1;
	}
	if (nTitles < 1) {
		strTitle.LoadString(IDS_NOTITLE);
	} else {
		int chosenTitle = (int)(randfloat() * nTitles);
		chosenTitle = min(chosenTitle, nTitles-1);
		strTitle.LoadString(chosenTitle + IDS_TITLE1);
	}
	return strdup(strTitle);
}


void AddStarsAux(CPtrArray &stars, int maxStars)
{
	int inserted, GetAvatarUpperBound();
	void *p;
	CString nick;

	POSITION pos = g_mapNickToPtr->GetStartPosition();
	while (pos) {
		g_mapNickToPtr->GetNextAssoc(pos, nick, p);
		CUserInfo *pui = (CUserInfo *) p;
		CAvatarX *newAv = GetAvatar(pui->GetAvatarID());
		// The cover stars the people in the room now: those who left drop off.
		if (!newAv->m_icon || pui->IsDeparted()) continue;
		BOOL usDeparted = FALSE;

        const int at = classic_panel::starInsertion(pui == g_puiSelf, stars.GetSize(), maxStars, [&](int i) {
            CAvatarX *other = (CAvatarX *)stars[i];
            CUserInfo *otherUser = (CUserInfo *)other->m_userInfo;
            return classic_panel::outranksStar(usDeparted != FALSE, newAv->m_nSends,
                                               otherUser->IsDeparted() != FALSE, other->m_nSends);
        });
        if (at >= 0) stars.InsertAt(at, newAv);
	}

	int starsSoFar = stars.GetUpperBound() + 1;
	if (starsSoFar >= maxStars) return;
#if 0
	// add duplicates as necessary to fill out panel...  (but for now, only if standalone...)
	if (GetConnectionStatus() != CX_DISCONNECTED) return;
	int avsUpper = GetAvatarUpperBound();
	for (int i = 1; i <= avsUpper; i++) {
		CAvatarX *newAv = GetAvatar(i);
		if (!newAv->m_icon) continue;
		CUserInfo *newPui = (CUserInfo *) newAv->m_userInfo;
		if (newPui && newPui->GetAvatarID() != newAv->m_avatarID && newAv->m_nSends > 0) {  // then we have changed avs ...
			int starsUpper = stars.GetUpperBound();
			inserted = FALSE;
			for (int j = starsSoFar; j <= starsUpper; j++) {
				CAvatarX *av = (CAvatarX *)(stars[j]);
				if (newAv->m_nSends > av->m_nSends) {
					stars.InsertAt(j, newAv);
					inserted = TRUE;
					break;
				}
			}
			// insert at end if there's room
			if (starsUpper <= maxStars - 1 && !inserted) stars.InsertAt(starsUpper+1, newAv);
		}
	}
#endif
}


BOOL CPanelElement::SetBBox(int left, int bottom, int right, int top)
{
	m_bbox.Top = (short) top;
	m_bbox.Left = (short) left;
	m_bbox.Bottom = (short) bottom;
	m_bbox.Right = (short) right;
	return TRUE;
}


CPanel::CPanel()
{
	// choose a set seed so that panel always refreshes the
	// same way.
	m_seed = rand();
	m_hasBorder = TRUE;
	m_backDrop.m_backID = GetChatDoc() ? GetChatDoc()->GetBackDropID() : 0;
}


CPanel::CPanel(const CPanel &p) {
	m_seed = p.m_seed;
	m_hasBorder = p.m_hasBorder;
	m_backDrop.m_backID = p.m_backDrop.m_backID;

	// copy avatars
	POSITION pos = p.m_bodies.GetHeadPosition();
	while (pos) {
		CBody *b = (CBody *) p.m_bodies.GetNext(pos);
		m_bodies.AddTail(b->Clone());
	}

	// copy balloons
	pos = p.m_elements.GetHeadPosition();
	while (pos) {
		CBalloon *oldB = (CBalloon *) p.m_elements.GetNext(pos);
		CBalloon *newB = oldB->Clone();
		int index = GetIndex(p.m_bodies, oldB->m_speaker);  // trick: must sub in new avatar
		POSITION bdyPos = m_bodies.FindIndex(index);
		CBody *matchingBody = (CBody *) m_bodies.GetAt(bdyPos);
		newB->m_speaker = matchingBody;
		m_elements.AddTail(newB);
	}
}


CPanel::~CPanel()
{
	POSITION pos = m_elements.GetHeadPosition();
	while (pos != NULL)
	{	// for each page
		CPanelElement *pe = (CPanelElement *) m_elements.GetNext(pos);
		delete pe;
	}

	pos = m_bodies.GetHeadPosition();
	while (pos != NULL)
	{
		CBody *bdy = (CBody *) m_bodies.GetNext(pos);
		delete bdy;
	}
}


CBody *CPanel::FetchSpeaker(UINT uID)
{
	POSITION pos = m_bodies.GetHeadPosition();

	while (pos != NULL)
	{
		CBody *bdy = (CBody *) m_bodies.GetNext(pos);
		if (bdy->m_avatarID == uID)
			return bdy;
	}

	CAvatarX *av = GetAvatar(uID);
	CBody *bdy = av->m_body->Clone();
	av->RecordBody(bdy);

	m_bodies.AddTail(bdy);
	return bdy;
}


BOOL CPanel::ReplaceBody(UINT id) {
	POSITION pos = m_bodies.GetHeadPosition();
	while (pos) {
		CBody *oldBdy = (CBody *) m_bodies.GetAt(pos);
		if (oldBdy->m_avatarID == id) {
			// Create a clone of the requested body, and substitute it.
			CAvatarX *av = GetAvatar(id);
			CBody *newBdy = av->m_body->Clone();
			newBdy->m_requested = TRUE;
			m_bodies.SetAt(pos, newBdy);
			av->RecordBody(newBdy);

			// Now replace body in all associated balloons
			POSITION p2 = m_elements.GetHeadPosition();
			while (p2) {
				CBalloon *b = (CBalloon *) m_elements.GetNext(p2);
				if (b->m_speaker->m_avatarID == id)
					b->m_speaker = newBdy;
			}
			// must be done *after* the b->m_speaker->m_avatarID test, since it may be b->m_speaker that's deleted.
			delete oldBdy;
			return TRUE;
		}
		m_bodies.GetNext(pos);
	}
	return FALSE;
}


BOOL CPanel::AvatarInPanel(UINT avID) {
	POSITION pos = m_bodies.GetHeadPosition();
	while (pos) {
		CBody *b = (CBody *) m_bodies.GetNext(pos);
		if (b->m_avatarID == avID) return TRUE;
	}
	return FALSE;
}

void CUnitPanel::Draw(CDC *dc, POINT *ul, RECT *dmgRect)
{
	RECT rect, oldClip, itemBox;

	rect.top = rect.left = 0;
	rect.right = CUnitPanelPage::m_unitWidth;
	rect.bottom = - CUnitPanelPage::m_unitHeight;

//	dc->FillSolidRect(&rect, RGB(randfloat()*255, randfloat()*255, randfloat()*255));
//	return;

	dc->GetClipBox(&oldClip);
	dc->IntersectClipRect(&rect);
	dc->IntersectClipRect(dmgRect);

	m_backDrop.Draw(dc, &rect, dmgRect);
//	DrawRoutes(dc, this);					

	// Draw each avatar
	POSITION pePos = m_bodies.GetHeadPosition();

	CBody *bdy = NULL;
	while (pePos != NULL)
	{
		bdy = (CBody *) m_bodies.GetNext(pePos);
		bdy->GetBBox(&itemBox);
		if (bbox_overlap(dmgRect, &itemBox))
			bdy->Draw(dc, NULL, dmgRect);
	}

	// Draw each panel element
	pePos = m_elements.GetTailPosition();
	while (pePos != NULL)
	{	// for each panel
		CPanelElement *pe = (CPanelElement *) m_elements.GetPrev(pePos);
		pe->GetBBox(&itemBox);
		if (bbox_overlap(dmgRect, &itemBox))
			pe->Draw(dc, NULL, dmgRect);
	}

	if (m_hasBorder)
		DrawBorder(dc, &rect);

	dc->SelectClipRgn(NULL, RGN_COPY);		// clear current clip
	dc->IntersectClipRect(&oldClip);		// reset old clip
}

void CUnitPanel::DrawBorder(CDC *dc, RECT *rect) {
	CPen *oldPen = dc->SelectObject(&m_borderPen);
	dc->BeginPath();
	dc->MoveTo(rect->left, rect->bottom);
	dc->LineTo(rect->left, rect->top);
	dc->LineTo(rect->right, rect->top);
	dc->LineTo(rect->right, rect->bottom);
	dc->CloseFigure();
	dc->EndPath();
	dc->StrokePath();

	dc->SelectObject(oldPen);
}


void CUnitPanel::LayoutAvatars() {
	BOOL OrderAvatars(CBodyRecord [], int&, CPtrArray&);
	CBodyRecord bRecs[MAXBDYPERFRAME];
	CPtrArray placed;
	classic_panel::Body metrics[MAXBDYPERFRAME]{};
	int bdyCount = 0;
	int nBodies = m_bodies.GetCount();

	// for now, lay them out in order
	ASSERT(nBodies > 0 && nBodies < MAXBDYPERFRAME);
	POSITION pos = m_bodies.GetHeadPosition();
	while (pos) {
		CBody *b = (CBody *) m_bodies.GetNext(pos);
		if (IsSpeaker(b)) { 	// Only grab the speakers 
			bRecs[bdyCount].m_body = b;
			bRecs[bdyCount].m_priority = BR_SPEAKER;
			bdyCount++;
		} else 
			delete b;					    // Other bodies get reclaimed
	}

	m_bodies.RemoveAll();

	OrderAvatars(bRecs, bdyCount, placed);
	ASSERT(bdyCount > 0);

    for (int i = 0; i < bdyCount; ++i) {
        short width, height, normHeight, headHeight, arrow;
        CBody* body = ((CBodyRecord*)placed[i])->m_body;
        body->GetDimInfo(width, height, normHeight, headHeight, arrow);
        metrics[i] = {width, height, normHeight, headHeight, arrow};
    }
    const auto camera = classic_panel::layoutBodies(
        std::span(metrics, static_cast<size_t>(bdyCount)),
        CUnitPanelPage::m_unitWidth, CUnitPanelPage::m_unitHeight,
        [] { return bZoomIn && !Establishing(); });
    if (camera.reduced) AdjustArtToCoord(0, 1.0);
    AdjustArtToCoord(camera.fixedY, camera.zoom);
    for (int i = 0; i < bdyCount; ++i) {
        CBody* body = ((CBodyRecord*)placed[i])->m_body;
        m_bodies.AddTail(body);
        const auto& m = metrics[i];
        body->SetBBox(m.x, m.top - m.height, m.x + m.width, m.top);
        body->m_arrowX = m.arrow;
    }

	void UpdateHistoresis(CPtrArray &, int);
	UpdateHistoresis(placed, bdyCount);
}

BOOL CUnitPanel::IsSpeaker(CBody *bdy) {
	if (bdy->m_requested) return TRUE;   // sort of makes them a speaker

	UINT avID = bdy->m_avatarID;
	POSITION pos = m_elements.GetHeadPosition();
	while (pos) {
		CPanelElement *e = (CPanelElement *) m_elements.GetNext(pos);
		if (e->GetType() & PE_BALLOON) {
			CBalloon *b = (CBalloon *) e;
			if (b->m_speaker->m_avatarID == avID) return TRUE;
		}
	}
	return FALSE;
}



RECT CUnitPanel::GetBalloonRect() {
	RECT brect;
	brect.left = brect.top = 0;
	brect.right = CUnitPanelPage::m_unitWidth;
	brect.bottom = -CUnitPanelPage::m_unitHeight / 2;
	if (m_hasBorder) {
		int penWidth = m_borderWidth;
		brect.left += penWidth;
		brect.right -= penWidth;
		brect.top -= penWidth;
	}

	return brect;
}


BOOL CUnitPanel::LayoutBalloons(char **pszRest, CDWordArray **pprgdwRestFormatting, char **pszURLStartInRest)
{
	int			nb = 0;
	CBalloon*	balloons[10];
	
	*pszRest = NULL;
	*pszURLStartInRest = NULL;
	*pprgdwRestFormatting = NULL;

	RECT		rcFreeRect = GetBalloonRect();
	POSITION	pos = m_elements.GetHeadPosition();

	srand(m_seed);	// always layout panel the same random way

	while (pos) {	// stash in an array for easy access
		CBalloon *nextBalloon = (CBalloon *) m_elements.GetNext(pos);
		balloons[nb++] = nextBalloon;
	}

	for (int i = 0; i < nb; i++)
		if (!LayoutBalloon(balloons, nb, i, rcFreeRect)) {  // best guess for layout
			if (i == 0 && nb == 1) {
				ForceFitBalloon(balloons[i], rcFreeRect, pszRest, pprgdwRestFormatting, pszURLStartInRest);
				return TRUE;
			} else return FALSE;
		}

	return TRUE;
}

void CUnitPanel::GetCloudEstimate(CBalloon *balloons[], int nb, int index, RECT& freeRect, RECT& brect) {
    CBalloon *balloon=balloons[index];
    int length, lineHeight;
    const int area=balloon->AreaEstimate(&length,&lineHeight);
    const bool box=(balloon->GetType() & PE_BOX) != 0;
    const auto cloud=classic_panel::estimateCloud(
        {freeRect.left,freeRect.top,freeRect.right,freeRect.bottom},length,area,
        box ? 0 : balloon->m_speaker->m_arrowX,box,
        [&] { return LowestPreviousBottom(balloons,index,freeRect.top); },
        [&] { return balloon->WidestWord(); }, [] { return randfloat(); });
    brect.left=cloud.left;
    brect.right=cloud.right;
}


BOOL CUnitPanel::LayoutBalloon(CBalloon *balloons[], int nb, int index, RECT& freeRect)
{
	BOOL itFit;
	RECT brect;

	GetCloudEstimate(balloons, nb, index, freeRect, brect);
	itFit = GetInterveningBBox(balloons, index, freeRect, brect);
	if (!itFit)
		return FALSE;

	CBalloon *balloon = balloons[index];
	if (!balloon->SetBBox(brect.left, brect.bottom, brect.right, brect.top))
		return FALSE;	// couldn't build a balloon with this text and size
	if (balloon->m_bbox.Top > -250)
		balloon->DockAtTop(freeRect.top);
	balloon->GetCloudBBox(&balloon->m_routeRgn);	// y not significant (note: this doesn't exactly provide disjoint routeRgns.  Fix)
	if (balloon->m_routeRgn.Bottom < freeRect.bottom + MINHOOKHEIGHT)
		return FALSE;
	AdjustRouteRgns(balloons, index);
	return TRUE;
}


void CUnitPanel::AdjustArtToCoord(int fixedY, double zoomFactor) {
	if (m_backDrop.m_mode == BF_NOZOOM) zoomFactor = 1.0;

	int logHeight = ROUND(CUnitPanelPage::m_unitHeight / zoomFactor);
	int logWidth = ROUND(CUnitPanelPage::m_unitWidth / zoomFactor);
	int newFixedY = ROUND(fixedY / zoomFactor);
	int delta = fixedY - newFixedY;
	m_backDrop.SetBBox(0, -logHeight + delta, logWidth, delta);
}


void CUnitPanel::RearrangeBalloons(CBalloon *balloons[], int nb, RECT& freeRect) {
}

void	
CUnitPanel::OnClickHotLink(
UINT   nLink,
LPCSTR pszLinkText)
{
	CString strCompare;

	strCompare.LoadString (IDS_NO_CHAR_HOTLINK);
	if (!lstrcmpi (pszLinkText, strCompare)) {
		POSITION pos = m_bodies.GetHeadPosition ();
		if (pos) {
			CAvatarX* pAv = GetAvatar (((CBody *)m_bodies.GetAt (pos))->m_avatarID);
			CUserInfo * pui = pAv ? (CUserInfo*)pAv->m_userInfo : NULL;
			if (pui != NULL && !pui->IsAvatarReal ()) {
				theApp.StartDownloadingAvatar (pui, GetChatDoc (), TRUE);
			}
		}
	}
}


CPage::~CPage() {
	POSITION pos = m_panels.GetHeadPosition();
	while (pos != NULL)	{							// for each page
		CPanel *panel = (CPanel *) m_panels.GetNext(pos);
		delete panel;
	}
}


CPanel *CPage::RemoveLastPanel() {
	// following refresh would be elegant, but it causes double repaints. why? 
//	RefreshLastPanel();	// so that it redraws
	return ((CPanel *) m_panels.RemoveTail());
}


CSize CUnitPanelPage::GetScrollPage() {
	return CSize(m_unitWidth + m_vInterstice, m_unitHeight + m_hInterstice);
}

void CUnitPanelPage::RefreshLastPanel() {
	int nPanels = m_panels.GetCount();
	ASSERT(nPanels > 0);
	nPanels--;
	RefreshPanelN(nPanels);
}

void CUnitPanelPage::RefreshPanelN(int nPanels) {	// nPanels starts at 0
	CDamage d;
	void UpdateViewsX(CView* pSender, LPARAM lHint = 0L, CObject* pHint = NULL, BOOL scrollToView = FALSE);

	// Calculate area that will be damaged
	int panelsToLeft = (nPanels % m_panelsPerRow);
	d.m_g.left = m_leftX + panelsToLeft * m_unitWidth;
	if (panelsToLeft > 0) d.m_g.left += m_vInterstice * panelsToLeft;
	int panelsAbove = nPanels / m_panelsPerRow;
	d.m_g.top = m_topY - (panelsAbove * m_unitHeight);
	if (panelsAbove > 0) d.m_g.top -= m_hInterstice * panelsAbove;
	d.m_g.bottom = d.m_g.top - m_unitHeight;
	d.m_g.right = d.m_g.left + m_unitWidth;

	UpdateViewsX(m_doc->m_view, 0L, &d);
}
	

BOOL CUnitPanelPage::AddPanel(CPanel *newPanel) {	
	m_panels.AddTail(newPanel);
	RefreshLastPanel();
	return TRUE;
}


CBalloon *CUnitPanelPage::MakeBalloon(const char *szMesg, USHORT uModes, CDWordArray *prgdwFormatting, const char *szURLStart)
{
	switch (uModes)
	{
	case BM_SAY:
		return (new CBWoodringNormal(szMesg, prgdwFormatting, szURLStart));
	case BM_WHISPER:
		return (new CBWoodringWhisper(szMesg, prgdwFormatting, szURLStart));
	case BM_THINK:
		return (new CBWoodringThink(szMesg, prgdwFormatting, szURLStart));
	case BM_ACTION:
	case BM_ACTION|BM_SAY:
	case BM_ACTION|BM_THINK:
	case BM_ACTION|BM_WHISPER:
		return (new CBWoodringBox(szMesg, prgdwFormatting, szURLStart, uModes & BM_WHISPER));
	default:
		ASSERT(0);
		return (new CBWoodringNormal(szMesg, prgdwFormatting, szURLStart));	// security only - should never happen!
	}
}


BOOL CUnitPanelPage::AddLine(UINT uID, const char *szWords, USHORT uModes, CDWordArray *prgdwFormatting, const char *szURLStart)
{
	BOOL	bReplaceLast;
	CPanel	*pNewP, *pOldP;
//	void AddSemantics(CPanel *, const char *), PostSemantics(CPanel *, const char *);

	if (uModes == BM_ACTION)
		StartNewPanel();			// start new panel for boxes

	if (strcmp(szWords, "<Brk>") == 0)
	{	// Force a new panel, given the break char (for debugging)
		StartNewPanel();
		return TRUE;
	}

	if (strcmp(szWords, "<Chr>") == 0)
		return AddReaction(uID);

	g_bNewedPanel = FALSE;

	pOldP = (CUnitPanel*) m_panels.GetTail();
	if (m_newPanel || classic_panel::startsNewPanel((int)pOldP->m_elements.GetCount(), (int)m_panels.GetCount(), [&] { return pOldP->AvatarInPanel(uID); }))
	{
		pNewP = new CUnitPanel;
		m_newPanel = FALSE;
		bReplaceLast = FALSE;
		g_bNewedPanel = TRUE;
	}
	else
	{
		pNewP = pOldP->Clone();
		bReplaceLast = TRUE;
	}

	// AddSemantics(newP, words);

	// make a new balloon
	CBalloon *newBalloon = MakeBalloon(szWords, uModes, prgdwFormatting, szURLStart);
	if (!newBalloon)
		return FALSE;
	newBalloon->m_speaker = pNewP->FetchSpeaker(uID);
	
	pNewP->m_elements.AddTail(newBalloon);	// add balloon to panel

	// if char was in panel, for now, sub body
	pNewP->ReplaceBody(uID);

	pNewP->LayoutAvatars();					// make a best guess as to avatars & positioning

	char		*szLeftOverString = NULL, *szURLStartInLeftOver = NULL;
	CDWordArray	*prgdwLeftOverFormatting = NULL;

	if (!pNewP->LayoutBalloons(&szLeftOverString, &prgdwLeftOverFormatting, &szURLStartInLeftOver))
	{
		// if (pNewP->m_elements.GetCount() <= 1) return TRUE;  // Ignore utterance for now -- won't fit in panel
		delete pNewP;
		StartNewPanel();
		AddLine(uID, szWords, uModes, prgdwFormatting, szURLStart);
	}
	else
	{
		if (bReplaceLast)
		{
			RemoveLastPanel();
			delete pOldP;
		}
		//PostSemantics(pNewP, words);
		AddPanel(pNewP);
		void ResetAvatar(int);
		ResetAvatar(uID);   // Set the avatar to a new neutral position
		if (szLeftOverString)
		{
			AddLine(uID, szLeftOverString, uModes, prgdwLeftOverFormatting, szURLStartInLeftOver);
			free(szLeftOverString);
			if (szURLStartInLeftOver)
				delete [] szURLStartInLeftOver;
			FreeAndNullFormatting(&prgdwLeftOverFormatting);
		}
	}

	return TRUE;
}


BOOL CUnitPanelPage::AddReaction(UINT uID)
{
	BOOL	bReplaceLast;
	CPanel	*pNewP, *pOldP;
	
	pOldP = (CUnitPanel *) m_panels.GetTail();
	if (m_newPanel || pOldP->m_bodies.GetCount() >= 5 || m_panels.GetCount() < 2)
	{
		pNewP = new CUnitPanel;
		m_newPanel = FALSE;
		bReplaceLast = FALSE;
	}
	else
	{
		pNewP = pOldP->Clone();
		bReplaceLast = TRUE;
	}

	// if char was in panel, for now, sub body and redraw
	if (!pNewP->ReplaceBody(uID))
		pNewP->FetchSpeaker(uID);

	pNewP->LayoutAvatars();					// make a best guess as to avatars & positioning

	char		*szLeftOverString = NULL, *szURLStartInLeftOver = NULL;
	CDWordArray	*prgdwLeftOverFormatting = NULL;

	if (!pNewP->LayoutBalloons(&szLeftOverString, &prgdwLeftOverFormatting, &szURLStartInLeftOver))
	{
		delete pNewP;
		StartNewPanel();
		AddReaction(uID);
	}
	else
	{
		if (bReplaceLast)
		{
			RemoveLastPanel();
			delete pOldP;
		}
		AddPanel(pNewP);
		void ResetAvatar(int);
		ResetAvatar(uID);   // Set the avatar to a new neutral position
	}

	ASSERT(prgdwLeftOverFormatting == NULL);

	return TRUE;
}


void CUnitPanelPage::Draw(CPageView *pView, CDC *dc, POINT *, RECT *damage = NULL) 
{
	// First set up rDC for retained dib section
	RECT	panelRect;
	RECT	damageRel;			// damage rectangle in panel coords
	CDC		memDC;
	pnlDC = &memDC;

	VERIFY(memDC.CreateCompatibleDC(dc));

	// Palette Operations definitely needed, RamuM
	CPalette *oldPal;
	CPalette *curPal = dc->GetCurrentPalette();
#ifdef NOGLOBPAL
	if (oldPal = memDC.SelectPalette(GetPalette(pDC), TRUE))
#else NOGLOBAPAL
	if (oldPal = memDC.SelectPalette(curPal, TRUE))
#endif NOGLOBPAL
		memDC.RealizePalette();

	memDC.m_bPrinting = dc->m_bPrinting;	// this determines which set of bitmaps to use
	memDC.SetMapMode(dc->GetMapMode());
    if (!dc->IsPrinting() && dc->GetMapMode() == MM_ANISOTROPIC) {
        memDC.SetWindowExt(dc->GetWindowExt());
        memDC.SetViewportExt(dc->GetViewportExt());
    }

	// REGISB: added 09/15/97
	// Update text color
	memDC.SetTextColor(theApp.m_comicsColor);

	POINT point;
	GetBrushOrgEx(memDC.GetSafeHdc(),&point);
	int iOldMode = memDC.SetStretchBltMode(STRETCHMODE); //COLORONCOLOR);
	SetBrushOrgEx(memDC.GetSafeHdc(),point.x,point.y,&point);

	HBITMAP retSec;
	VERIFY(retSec = pView->GetRetSec(dc));
	CBitmap temp;
	CBitmap *retCBit = temp.FromHandle(retSec);
	CBitmap *bmpOld = memDC.SelectObject(retCBit); // must use a CBitmap


	int truePanelsPerRow = dc->IsPrinting() ? m_printPanelsPerRow : m_panelsPerRow;
	SetRect(&panelRect, 0, 0, m_unitWidth, -m_unitHeight);
	int panelCount = 0;
	POINT loc;
	loc.x = loc.y = 0;
	POSITION panelPos = m_panels.GetHeadPosition();
	while (panelPos != NULL) {						// for each panel
		// XXX - add panel intersection test (then must change loc incrementing)
		CPanel *panel = (CPanel *) m_panels.GetNext(panelPos);
		panelCount++;
		SetRect(&damageRel, damage->left-loc.x, damage->top-loc.y, damage->right-loc.x, damage->bottom-loc.y);
		if (bbox_overlap(&damageRel, &panelRect)) {
			panel->Draw(&memDC, &loc, &damageRel);
			if (!dc->m_bPrinting || !printBMP) {
				POINT loc2 = pView->AccountForScroll(&loc, TRUE, TRUE, dc->m_bPrinting);
				VERIFY(dc->BitBlt(loc2.x, loc2.y, m_unitWidth, -m_unitHeight, &memDC, 0, 0, SRCCOPY));
			} else PrintBMP();
		}
		if (panelCount % truePanelsPerRow == 0) {
			loc.x = 0;
			loc.y -= m_unitHeight + m_hInterstice;
		} else
			loc.x += m_unitWidth + m_vInterstice;
	}

	GetBrushOrgEx(memDC.GetSafeHdc(),&point);
	memDC.SetStretchBltMode(iOldMode);
	SetBrushOrgEx(memDC.GetSafeHdc(),point.x,point.y,&point);

	memDC.SelectObject(bmpOld);

	memDC.SelectPalette(oldPal,TRUE);
}


// note: rect guaranteed to be normalized
void CUnitPanelPage::GetBBox(RECT *rect) {
	rect->left = m_leftX;
	rect->top = m_topY;
	int nPanels = m_panels.GetCount();
	int nRows = (nPanels - 1) / m_panelsPerRow + 1;  // note: assumption that nPanels > 0
	int nColumns = min(nPanels, m_panelsPerRow);
	rect->right = m_leftX + nColumns * m_unitWidth + (nColumns - 1) * m_vInterstice;
	rect->bottom = m_topY - (nRows * m_unitHeight + (nRows - 1) * m_hInterstice);
} 


void CUnitPanelPage::AddTitle(const char *title) {
	CString starringStr;
	RECT border;

	CLabel *titleL = new CLabel(title, m_fiTitle);
	titleL->SetBBox(0, -m_unitHeight/2, m_unitWidth, -100);
	titleL->GetBBox(&border);
	starringStr.LoadString(ID_STARRING);
	CLabel *starringL = new CLabel(starringStr, m_fiShout);
	starringL->SetBBox(0, -m_unitHeight, m_unitWidth, border.bottom);
	CUnitPanel *newPanel = new CUnitPanel;
	newPanel->m_hasBorder = FALSE;
	newPanel->m_backDrop.m_backID = 0;				// no background
	newPanel->m_elements.AddTail(titleL);
	newPanel->m_elements.AddTail(starringL);
	starringL->GetBBox(&border);
	AddStars(newPanel, border.bottom);
	AddPanel(newPanel);
}


void CUnitPanelPage::UpdateTitle() {
	if (m_panels.IsEmpty())
		AddTitle(GetChatDoc()->GetComicsTitle());
	else {
		CUnitPanel *firstPanel = (CUnitPanel *) m_panels.GetHead();
		int count = firstPanel->m_elements.GetCount();
		for (int i = 0; i < count-2; i++) 			// -2 leaves in the title and starring labels
			delete ((CPanelElement *)firstPanel->m_elements.RemoveTail());
		CLabel *starring = (CLabel *) firstPanel->m_elements.GetTail();
		RECT border;
		starring->GetBBox(&border);
		AddStars(firstPanel, border.bottom);
		RefreshPanelN(0);
	}
}


void CUnitPanelPage::ShowInfo(USHORT avID, const char *szInfo, char cHotLinkChar)
{
	// szInfo is a control full string

	CString			strFormatted;
	CDWordArray*	prgdwFormatting = new CDWordArray;
	CDWordArray*	prgdwRestFormatting = NULL;
	RECT			rcBorder;

	void Capitalize(char *);

	char* szControlFull = strdup(szInfo);

	Capitalize(szControlFull);

	char* szControlLess = SzControlLess(szControlFull, prgdwFormatting);
	if (cHotLinkChar != 0) {
		extern CDWordArray* MarkHotLinks(CDWordArray*, char *, char);
		prgdwFormatting = MarkHotLinks (prgdwFormatting, szControlLess, cHotLinkChar);
	}
	
	int iMaxBoxHeight = (int) (m_unitHeight * MAXINFOTEXTHEIGHT);

	while (TRUE)
	{
		CUnitPanel	*newPanel = new CUnitPanel;
		int			iMargin = newPanel->m_borderWidth + INFOMARGIN;
		char		*szRest = NULL;
		CLabel		*box;
		 
		if (cHotLinkChar != 0)
			box = new CHotLinkLabel(szControlLess, m_fiWNormal, prgdwFormatting);
		else
			box = new CLabel(szControlLess, m_fiWNormal, prgdwFormatting);

		box->m_format |= FT_LEFT_JUSTIFY;
		newPanel->m_elements.AddTail(box);

		int			iTop = (int)(-100 * ((float) m_unitHeight / 4860)) - box->m_fontI->m_topOffset;
		int			iBottom = iTop - iMaxBoxHeight;

		box->SetBBox(iMargin, iBottom, m_unitWidth-iMargin, iTop);
		box->GetBBox(&rcBorder);

		if (rcBorder.bottom < iBottom)
		{
			szRest = box->SplitHeight(iMaxBoxHeight, &prgdwRestFormatting);
			box->GetBBox(&rcBorder);
		}
		// center text box (text inside box is ragged-right)
		int iBoxWidth = rcBorder.right - rcBorder.left;
		int iNewLeftX = (m_unitWidth - iBoxWidth) / 2;
		box->SetBBox(iNewLeftX, rcBorder.bottom, iNewLeftX + iBoxWidth, rcBorder.top);

		CEmotion neutral(0.0, 0.0);
		CBody *bdy = GetAvatar(avID)->GetBodyFromEmotion(neutral);
		bdy->SetBBox(iMargin, -m_unitHeight, m_unitWidth-iMargin, rcBorder.bottom);
		newPanel->m_bodies.AddTail(bdy);

		newPanel->m_backDrop.m_backID = 0;			// no background for now
		AddPanel(newPanel);
		StartNewPanel();							// no adding to this one!

		if (szControlLess != szControlFull)
			free(szControlLess);
		szControlLess = szRest;
		FreeAndNullFormatting(&prgdwFormatting);
		if (!szRest) break;
		prgdwFormatting = prgdwRestFormatting;
	}

	free(szControlFull);
}


void CUnitPanelPage::AddStars(CUnitPanel *panel, int topY) {
	CPtrArray stars;
	CPtrArray sLabels;
	if (MyAvatarID() == 0) return;	// not registered yet
	CAvatarX *myAv = MyAvatar();
	int GetAvatarUpperBound();
	CString avatarCredit;

//	avatarCredit.LoadString(ID_AVATAR_CREDIT);

	int lineHeight = m_fiShout->m_lineHeight;
	const auto rows = classic_panel::castRows(m_unitHeight, -topY, lineHeight);
	int rowHeight = rows.height;
	topY = -rows.firstTop;
	int maxStars = rows.capacity;
	topY -= rowHeight;			// start at bottom of first row

	// first get those that are actually logged in (one per person)
	AddStarsAux(stars, maxStars);
	int nStars = min(maxStars, stars.GetUpperBound()+1);
	int maxWidth = 0;

	for (int i = 0; i < nStars; i++)
	{
		RECT bbox;
		const char *szNickname;
			
		CAvatarX *star = (CAvatarX *)stars[i];
		star->GetScreenName(&szNickname);

		CStarLabel *label = new CStarLabel(szNickname, m_fiShout);
		label->SetBBox(0, -m_unitHeight, m_unitWidth, 0);
		label->GetBBox(&bbox);
		sLabels.Add(label);
		maxWidth = max(maxWidth, bbox.right - bbox.left);
	}

	int iconOffset = classic_panel::castLeft(m_unitWidth, maxWidth);
	int textOffset = iconOffset + ICONSIZE + ICONSPACE;
	int iconVdisp = (rowHeight - ICONSIZE)/2;			// center text or icon vertically in row
	int textVdisp = (rowHeight - lineHeight)/2;

	for (i = 0; i < nStars; i++)
	{
		((CStarLabel*) sLabels[i])->m_format |= FT_LEFT_JUSTIFY;
		CBodyUnary *b = new CBodyUnary(((CAvatarX*) stars[i])->m_avatarID);
		// The remastered neutral face when the character has one, as in
		// the member list; otherwise the original cast icon.
		USHORT ColorPortraitPoseID(CAvatarX* avatar);
		const USHORT portrait = ColorPortraitPoseID((CAvatarX*) stars[i]);
		b->m_bodyID = portrait ? portrait : ((CAvatarX*) stars[i])->m_icon;
		int vertOffset = 
			b->SetBBox(iconOffset, topY+iconVdisp, iconOffset+ICONSIZE, topY+ICONSIZE+iconVdisp);
		panel->m_elements.AddTail(b);
		((CStarLabel*) sLabels[i])->SetBBox(textOffset, topY+textVdisp, m_unitWidth, topY+lineHeight+textVdisp);
		panel->m_elements.AddTail((CStarLabel*) sLabels[i]);
		topY -= rowHeight;
	}
}


void CUnitPanelPage::PageSizeInPanels(CPrintInfo *pInfo, int &panelsWide, int &panelsHigh) {
	int pageWidth = pInfo->m_rectDraw.right - pInfo->m_rectDraw.left;
	int pageHeight = pInfo->m_rectDraw.top - pInfo->m_rectDraw.bottom;

	// panelsHigh equation below derives from the fact that
	// panelsHigh * m_unitHeight + (panelsHigh - 1) * m_hInterstice < pageHeight
	const auto grid = classic_panel::printGrid(pageWidth, pageHeight, m_unitWidth, m_unitHeight, m_vInterstice, m_hInterstice);
	panelsHigh = grid.rows;
	panelsWide = grid.columns;
}


void CUnitPanelPage::PreparePrintDC(CDC *pDC, CPrintInfo *pInfo, int pageNum) {
	CPoint vpOrigin;
	RECT clipRect;
	int panelsWide, panelsHigh, startPanelRow, mapY;

	int pageWidth = pInfo->m_rectDraw.right - pInfo->m_rectDraw.left;
	int pageHeight = pInfo->m_rectDraw.top - pInfo->m_rectDraw.bottom;

	PageSizeInPanels(pInfo, panelsWide, panelsHigh);
	m_printPanelsPerRow = panelsWide;				// here we cache this value (side effect, oh well)

	const auto grid = classic_panel::printGrid(pageWidth, pageHeight, m_unitWidth, m_unitHeight, m_vInterstice, m_hInterstice);
	vpOrigin.x = grid.left;
	vpOrigin.y = -grid.top;
	// now calculate the y that should be mapped to vpOrigin.y
	startPanelRow = (pageNum-1) * panelsHigh;
	mapY = startPanelRow * (m_unitHeight + m_hInterstice);
	// pDC->SetWindowOrg(-vpOrigin.x, -(mapY - vpOrigin.y));
	SetPrintOffset(-vpOrigin.x, -mapY - vpOrigin.y);

	clipRect.left = vpOrigin.x;
	clipRect.top = vpOrigin.y;
	clipRect.right = clipRect.left + panelsWide * m_unitWidth + (panelsWide-1) * m_vInterstice;
	clipRect.bottom = clipRect.top - panelsHigh * m_unitHeight - (panelsHigh-1) * m_hInterstice;
	pDC->IntersectClipRect(&clipRect);
}


int CUnitPanelPage::GetPhysicalPageCount(CPrintInfo *pInfo) {
	int panelsWide, panelsHigh, panelCount;

	PageSizeInPanels(pInfo, panelsWide, panelsHigh);
	panelCount = m_panels.GetCount();
	return classic_panel::PrintGrid{panelsWide, panelsHigh, 0, 0}.pageCount(panelCount);
}



/* BEGIN BLOCK FOR SIGGRAPH PIX */
UINT bdyOrder[] = {2, 1};						// FOR SIGGRAPH PIX
BOOL dirOrder[] = {FALSE, TRUE};				// FOR SIGGRAPH PIX

void DoForcedOrdering(CBodyRecord bdys[], int recCount, CPtrArray &bdyArray) {
	TRACE("Entering forced w/ reccount of %d.\n", recCount);
	for (int i = 0; i < sizeof(bdyOrder)/sizeof(UINT); i++) {
		for (int j = 0; j < recCount; j++) {
			if (bdys[j].m_body->m_avatarID == bdyOrder[i]) {
				bdys[j].m_body->m_flip = dirOrder[i];
				bdyArray.Add(bdys+j);
				break;
			}
		}
	}
	ASSERT(recCount == bdyArray.GetUpperBound()+1);   // if not, a body not in bdyOrder!
	TRACE("Leaving forced w/ placed of %d.\n", bdyArray.GetUpperBound()+1);
}
/* END BLOCK FOR SIGGRAPH PIX */

		
#if 0
void PrintBodyAvID(CPanel *p, const char *str) {
	POSITION pos = p->m_bodies.GetHeadPosition();
	int i = 0;
	while (pos) {
		CBody *bdy = (CBody *) p->m_bodies.GetNext(pos);
		TRACE("(%x) %s: body #%d has av of %d.\n", p, str, i++, bdy->m_avatarID);
	}
	pos = p->m_elements.GetHeadPosition();
	i = 0;
	while (pos) {
		CBalloon *b = (CBalloon *) p->m_bodies.GetNext(pos);
		TRACE("(%x) %s: balloon #%d has av of %d.\n", p, str, i++, b->m_speaker->m_avatarID);
	}
}
#endif

#if 0
/* Explicitly commented by RamuM
CPalette *lastPal;

void InstallGrays(CDC *dc, BOOL realize = FALSE) {
	LOGPALETTE *lp = (LOGPALETTE *) malloc(sizeof(LOGPALETTE) + sizeof(PALETTEENTRY) * 255);

	lp->palVersion = 0x300;
	lp->palNumEntries = 256;
	for (int i = 0; i < 256; i++) {
		lp->palPalEntry[i].peRed = i;
		lp->palPalEntry[i].peGreen = i;
		lp->palPalEntry[i].peBlue = i;
		lp->palPalEntry[i].peFlags = 0;
	}

	CPalette *pal = new CPalette();  // This is not being cleaned up - TEST XXXXXXXXXXXXX
	lastPal = pal;
	VERIFY(pal->CreatePalette(lp));
	VERIFY(dc->SelectPalette(pal, FALSE));    // should save and reinstall old palette?
	if (realize) {
		int n = dc->RealizePalette();
		TRACE("%d colors realized.\n", n);
	}
	free(lp);
}

void DrawLines(CDC *dc) {
	for (int i = 0; i < 256; i++) {
		CPen pen(PS_SOLID, 30, PALETTERGB(i, i, i));
		CPen *oldPen = dc->SelectObject(&pen);
		dc->MoveTo(i*15, 0);
		dc->LineTo(i*15, -8000);
		dc->SelectObject(oldPen);
	}
}

*/
#endif

//#define PAGEHEIGHT ((int)(10.5 * 1440)) // printable page 10.5" high, 1440 units/inch
//#define PAGEWIDTH  ((int)(8.15 * 1440))	// printable page 8.15" wide, 1440 units/inch

// REGISB 09/17/97 not used
//void ForceFitLabel(CLabel *pLabel, RECT &rcFreeRect, char **pszRest, CDWordArray **pprgdwRestFormatting)
//{
//*pszRest = pLabel->SplitHeight(rcFreeRect.top - rcFreeRect.bottom, pprgdwRestFormatting);
//}

