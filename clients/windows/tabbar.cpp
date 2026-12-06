#include "stdafx.h"

#include "chat.h"
#include "userinfo.h"
#include "chatprot.h"
#include "binddoc.h"
#include "chatdoc.h"

#include "tabbar.h"
#include "chatbars.h"
#include "resource.h"
#include "ui.h"
#include "uitheme.h"
#include "protsupp.h"
#include "childfrm.h"

extern CChatApp theApp;


/////////////////////////////////////////////////////////////////////////////
// CTabBar

CTabBar::CTabBar()
{
	m_bDeleteFont	= FALSE;
	m_lLargestTab	= 64L;	// magic number

	LOGFONT	logFont;
	theApp.m_fontGui.GetLogFont(&logFont);

	CString strRoomTabFontWeight;
	strRoomTabFontWeight.LoadString(IDS_ROOMTAB_FONTWEIGHT);
	logFont.lfWeight = atoi(strRoomTabFontWeight);
	if (m_font.CreateFontIndirect(&logFont))
		m_bDeleteFont = TRUE;
}

CTabBar::~CTabBar()
{
	if (m_bDeleteFont)
		m_font.DeleteObject();
}


LRESULT CTabBar::OnChatDpiChanged(WPARAM, LPARAM)
{
    if (!m_tabCtrl.GetSafeHwnd()) return 0;
    LOGFONT font = {};
    theApp.m_fontGui.GetLogFont(&font);
    font.lfHeight = -DpiScale(12);
    font.lfWeight = FW_NORMAL;
    lstrcpyn(font.lfFaceName, ui::UiFaceName(), LF_FACESIZE);
    CFont next;
    if (next.CreateFontIndirect(&font)) {
        m_tabCtrl.SetFont(&next);
        m_font.DeleteObject();
        m_font.Attach(next.Detach());
        m_bDeleteFont = TRUE;
    }
    CImageList icons;
    if (LoadChatCommandImages(icons,IDB_TABS,CSize(DpiScale(16),DpiScale(16)))) {
        m_tabCtrl.SetImageList(&icons);
        m_images.DeleteImageList();
        m_images.Attach(icons.Detach());
    }
    CRect client;
    GetClientRect(&client);
    m_tabCtrl.SetWindowPos(NULL,0,DpiScale(2),client.Width(),DpiScale(27),SWP_NOZORDER);
    return 0;
}

BEGIN_MESSAGE_MAP(CTabBar, CControlBar)
    ON_MESSAGE(WM_CHAT_DPI_CHANGED, OnChatDpiChanged)
	//{{AFX_MSG_MAP(CTabBar)
	ON_WM_CREATE()
	ON_WM_SIZE()
	ON_NOTIFY(TCN_SELCHANGE, IDC_TAB1, OnSelchangeTab)
	ON_WM_ERASEBKGND()
	//}}AFX_MSG_MAP
	ON_NOTIFY(TCN_KEYDOWN,IDC_TAB1,OnKeyDown)
END_MESSAGE_MAP()


/////////////////////////////////////////////////////////////////////////////
// CTabBar message handlers

BOOL CTabBar::OnEraseBkgnd(CDC* pDC) 
{
	// For some unknown reason, pDC sometimes is a CClientDC that's invalid (doesn't
	// have a m_hWnd associated with it.  So we need to create our own.  Sigh. Investigate!
	// Seems to happen when we hide the tab control
//	CClientDC dc(this);
	COLORREF clr = ToolbarPaper();
	RECT rect;

	GetClientRect(&rect);
	pDC->FillSolidRect(&rect, clr);
	return TRUE;
}


// REGISB 10/24/97 This method is never called - removing
//CSize CTabBar::CalcFixedLayout(BOOL bStretch, BOOL bHorz) {
//	OutputDebugString("CTabBar::CalcFixedLayout\n");
//	CWnd *parent = GetParent();
//	RECT rect;
//	parent->GetClientRect(&rect);
//
//	return bHorz ? CSize(rect.right, 25) : CSize(20, rect.bottom);
//}


CSize CTabBar::CalcDynamicLayout(int nLength, DWORD dwMode)
{
	static int iLength = 0;

//#ifdef DEBUG
//	BOOL b = dwMode & LM_STRETCH;
//	BOOL c = dwMode & LM_HORZ;
//	BOOL d = dwMode & LM_MRUWIDTH;
//	BOOL e = dwMode & LM_HORZDOCK;
//	BOOL f = dwMode & LM_VERTDOCK;
//	BOOL g = dwMode & LM_LENGTHY;
//	BOOL h = dwMode & LM_COMMIT;
//	TRACE("CTabBar::CalcDynamicLayout dwMode=%d, nLength=%d, iLength=%d\n", dwMode, nLength, iLength);
//	TRACE("LM_STRETCH=%d, LM_HORZ=%d, LM_MRUWIDTH=%d, LM_HORZDOCK=%d, LM_VERTDOCK=%d, LM_LENGTHY=%d, LM_COMMIT= %d\n", b,c,d,e,f,g,h);
//#endif // DEBUG

	CWnd*	pParentWnd = GetDockingFrame();
	RECT	rect;

	ASSERT(pParentWnd);
	pParentWnd->GetWindowRect(&rect);

	if (dwMode == LM_HORZ)
		iLength = max(nLength, m_lLargestTab + 64L);
	else
		if (dwMode == LM_HORZ+LM_HORZDOCK && nLength == 0)
			iLength = max(iLength, m_lLargestTab + 64L);
		else
			if (dwMode == LM_HORZ+LM_HORZDOCK && nLength == -1)
			{
				iLength = iLength ? iLength : max(rect.right - rect.left - 100, m_lLargestTab + 64L);
				return CSize(rect.right - rect.left, DpiScale(29));
			}

	return CSize(iLength, DpiScale(29));
}


int CTabBar::OnCreate(LPCREATESTRUCT lpCreateStruct) 
{
	if (CControlBar::OnCreate(lpCreateStruct) == -1)
		return -1;

	RECT r;
	GetClientRect(&r);
	r.top = 5;
//	r.bottom = 15;
	
	m_tabCtrl.Create(WS_CHILD | TCS_HOTTRACK/*| WS_VISIBLE | TCS_BUTTONS*/, r, this, IDC_TAB1);

	if (m_bDeleteFont)
		m_tabCtrl.SetFont(&m_font, FALSE);

	m_images.Create(IDB_TABS, 16, 4, RGB(0, 255, 0));
	m_tabCtrl.SetImageList(&m_images);
	OnChatDpiChanged(0,0);
	
	return 0;
}


void CTabBar::OnSize(UINT nType, int cx, int cy) 
{
	// OutputDebugString("CTabBar::OnSize\n");
	CControlBar::OnSize(nType, cx, cy);
	RECT rect;
	m_tabCtrl.GetWindowRect(&rect);
	m_tabCtrl.SetWindowPos(NULL, 0, 0, cx, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER);
}


void CTabBar::OnSelchangeTab(NMHDR* pNMHDR, LRESULT* pResult) 
{
	//OutputDebugString("CTabBar::OnSelchangeTab\n");

	BOOL bHasFocus = ::GetFocus () == pNMHDR->hwndFrom;

	int sel = m_tabCtrl.GetCurSel();
	ASSERT(sel >= 0);
	ActivateWindow(GetTabDoc(sel));
	if (bHasFocus)
		::SetFocus (pNMHDR->hwndFrom);	// Restore focus back to tab control.

	*pResult = 0;
}


CChatDoc *CTabBar::GetTabDoc(int index) {
	TC_ITEM tcItem;
	tcItem.mask = TCIF_PARAM;
	m_tabCtrl.GetItem(index, &tcItem);
	return ((CChatDoc *)tcItem.lParam);
}


void CTabBar::AddMDITab(const char *szChanName, CChatDoc *pDoc, BOOL bSelectIt /* = TRUE */)
{
	//OutputDebugString("CTabBar::AddMDITab\n");
	RECT	rect;
	TC_ITEM tcItem;
	CString strTabName;
	int		iPlace = 0, nTabs = m_tabCtrl.GetItemCount();

	if (nTabs == 0)
		m_tabCtrl.ShowWindow(SW_SHOWNOACTIVATE); // keep invisible until tabs added due to refresh bug

	// Tabs are grouped by server, in the order the servers were opened: each
	// server's status window, then its rooms in alphabetical order.
	const int number = pDoc->m_pConn ? pDoc->m_pConn->m_number : 0;
	for (int i = 0; i < nTabs; i++)
	{
		CChatDoc *doc2 = GetTabDoc(i);
		const int number2 = doc2->m_pConn ? doc2->m_pConn->m_number : 0;
		bool before;
		if (number != number2)
			before = number < number2;
		else if (pDoc->m_bStatusView || doc2->m_bStatusView)
			before = pDoc->m_bStatusView && !doc2->m_bStatusView;
		else
		{
			GetTabString(i, strTabName);
			before = stricmp(szChanName, strTabName) < 0;
		}
		if (before)
			break;
		iPlace++;
	}

	tcItem.mask    = TCIF_TEXT | TCIF_IMAGE | TCIF_PARAM;
	tcItem.pszText = (char*) szChanName;
	tcItem.iImage  = pDoc->m_bStatusView ? 2 : 0; // XXX
	tcItem.lParam  = reinterpret_cast<LPARAM>(pDoc);

	m_tabCtrl.InsertItem(iPlace, &tcItem);
	if (bSelectIt)
		m_tabCtrl.SetCurSel(iPlace);
	m_tabCtrl.GetItemRect(iPlace, &rect);

	if ((rect.right - rect.left) > m_lLargestTab)
		m_lLargestTab = rect.right - rect.left;

	pDoc->m_bNewContent = FALSE;
}


void SetActiveTab(CChatDoc *pDoc)
{
	//OutputDebugString("SetActiveTab\n");
	CTabBar *pTB = GetTabBar();
	if (!pTB)
		return;
	int i = pTB->FindTabNum(pDoc);
	if (i > -1)
		pTB->m_tabCtrl.SetCurSel(i);
}


void CTabBar::SetTabIcon(int tabNum, int iIcon) {
	//OutputDebugString("CTabBar::SetTabIcon\n");
	TC_ITEM tcItem;
	tcItem.mask = TCIF_IMAGE;
	tcItem.iImage = iIcon;
	m_tabCtrl.SetItem(tabNum, &tcItem);
}


void CTabBar::GetTabString(int i, CString &name) {
	//OutputDebugString("CTabBar::GetTabString\n");
	TC_ITEM tcItem;
	char textBuff[100];
	tcItem.mask = TCIF_TEXT;
	tcItem.cchTextMax = sizeof(textBuff);
	tcItem.pszText = textBuff;
	m_tabCtrl.GetItem(i, &tcItem);
	name = tcItem.pszText;
}


void CTabBar::DelMDITab(int iTab) {
	//OutputDebugString("CTabBar::DelMDITab\n");
	if (iTab > -1)
	{
		RECT rect;
	
		m_tabCtrl.GetItemRect(iTab, &rect);
		m_tabCtrl.DeleteItem(iTab);

		int nTabs = m_tabCtrl.GetItemCount();
		if (0 == nTabs)
		{
			m_tabCtrl.ShowWindow(SW_HIDE);	// keep invisible w/o tabs, due to refresh bug
			m_lLargestTab = 64L;
		}
		else
			if ((rect.right - rect.left) == m_lLargestTab)
			{
				// largest tab was just removed
				m_lLargestTab = 64L;
				for (int i = 0; i < nTabs; i++)
				{
					m_tabCtrl.GetItemRect(i, &rect);
					if ((rect.right - rect.left) > m_lLargestTab)
						m_lLargestTab = rect.right - rect.left;
				}
			}
	}
}


int CTabBar::FindTabNum(CChatDoc *doc) {
	//OutputDebugString("CTabBar::FindTabNum\n");
	int nTabs = m_tabCtrl.GetItemCount();
	for (int i = 0; i < nTabs; i++)
		if (doc == GetTabDoc(i)) return i;

	return -1;
}

void 
CTabBar::OnKeyDown(
NMHDR* pNMHDR, 
LRESULT* pResult)
{
	NMTCKEYDOWN * pnm = (NMTCKEYDOWN*)pNMHDR;
	if (pnm->wVKey == VK_TAB)
	{
		GetChatDoc ()->CycleFocus (CHATFOCUS_TABBAR, GetKeyState (VK_SHIFT) & 0x8000);
	}
}

BEGIN_MESSAGE_MAP(CTabBarTabCtrl, CTabCtrl)
	ON_WM_GETDLGCODE()
	ON_WM_CHAR()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_CAPTURECHANGED()
	ON_WM_RBUTTONUP()
	ON_WM_CONTEXTMENU()
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// Dragging a tab out, and the tab menu

void CTabBarTabCtrl::OnLButtonDown(UINT nFlags, CPoint point)
{
	CTabCtrl::OnLButtonDown(nFlags, point);		// chooses the tab
	TCHITTESTINFO hit = { { point.x, point.y }, 0 };
	m_dragTab = GetItemCount() > 1 ? HitTest(&hit) : -1;	// the main window keeps one tab
	if (m_dragTab >= 0)
	{
		m_dragFrom = point;
		SetCapture();
	}
}

void CTabBarTabCtrl::OnMouseMove(UINT nFlags, CPoint point)
{
	CTabCtrl::OnMouseMove(nFlags, point);
	if (m_dragTab < 0 || !(nFlags & MK_LBUTTON))
		return;
	// Out of the tab bar, by more than a nudge: the tab becomes a window
	// under the mouse, and goes on following it.
	CRect strip;
	GetClientRect(&strip);
	strip.InflateRect(0, DpiScale(24));
	if (strip.PtInRect(point))
		return;
	CTabBar* bar = (CTabBar*) GetParent();
	CChatDoc* doc = bar->GetTabDoc(m_dragTab);
	m_dragTab = -1;
	ReleaseCapture();
	ClientToScreen(&point);
	DetachTab(doc, point, TRUE);
}

void CTabBarTabCtrl::OnLButtonUp(UINT nFlags, CPoint point)
{
	const bool tracking = m_dragTab >= 0;
	m_dragTab = -1;
	if (tracking && GetCapture() == this)
		ReleaseCapture();
	CTabCtrl::OnLButtonUp(nFlags, point);
}

void CTabBarTabCtrl::OnCaptureChanged(CWnd* pWnd)
{
	m_dragTab = -1;
	CTabCtrl::OnCaptureChanged(pWnd);
}

void CTabBarTabCtrl::OnRButtonUp(UINT, CPoint point)
{
	TCHITTESTINFO hit = { { point.x, point.y }, 0 };
	const int tab = HitTest(&hit);
	if (tab < 0)
		return;
	ClientToScreen(&point);
	ShowTabMenu(tab, point);
}

void CTabBarTabCtrl::OnContextMenu(CWnd*, CPoint point)
{
	// From the keyboard (Shift+F10 or the menu key): the chosen tab's menu.
	const int tab = GetCurSel();
	if (tab < 0)
		return;
	if (point.x == -1 && point.y == -1)
	{
		CRect item;
		GetItemRect(tab, &item);
		point = CPoint(item.left, item.bottom);
		ClientToScreen(&point);
	}
	ShowTabMenu(tab, point);
}

enum { kTabNewWindow = 1, kTabProperties, kTabLeave, kTabRoomList, kTabCloseOthers };

void CTabBarTabCtrl::ShowTabMenu(int tab, CPoint ptScreen)
{
	CTabBar* bar = (CTabBar*) GetParent();
	CChatDoc* doc = bar->GetTabDoc(tab);
	if (!doc)
		return;
	const bool status = doc->m_bStatusView != FALSE;
	const bool inRoom = !status && doc->GetConnectionStatus() == CX_INCHANNEL;
	int others = 0;
	for (int i = 0; i < GetItemCount(); i++)
	{
		CChatDoc* other = bar->GetTabDoc(i);
		if (other && other != doc && !other->m_bStatusView && other->m_pConn == doc->m_pConn)
			others++;
	}

	CMenu menu;
	menu.CreatePopupMenu();
	// The main window keeps at least one tab, to drop windows back onto.
	menu.AppendMenu(MF_STRING | (GetItemCount() > 1 ? 0 : MF_GRAYED), kTabNewWindow, "Move to &New Window");
	menu.AppendMenu(MF_SEPARATOR);
	if (status)
		menu.AppendMenu(MF_STRING, kTabRoomList, "&Room List...");
	else
	{
		menu.AppendMenu(MF_STRING | (inRoom ? 0 : MF_GRAYED), kTabProperties, "Room &Properties...");
		menu.AppendMenu(MF_SEPARATOR);
		menu.AppendMenu(MF_STRING, kTabLeave, "&Leave Room");
		menu.AppendMenu(MF_STRING | (others ? 0 : MF_GRAYED), kTabCloseOthers, "Leave &Other Rooms");
	}
	const UINT choice = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
	                                        ptScreen.x, ptScreen.y, this);
	if (!choice)
		return;

	// Commands go to the tab's own room.
	CFrameWnd* frame = doc->m_client ? doc->m_client->GetParentFrame() : NULL;
	switch (choice)
	{
	case kTabNewWindow:
	{
		CRect item;
		GetItemRect(tab, &item);
		CPoint at(item.left + DpiScale(40), item.bottom + DpiScale(60));
		ClientToScreen(&at);
		DetachTab(doc, at, FALSE);
		break;
	}
	case kTabProperties:
		ActivateWindow(doc);
		if (frame) frame->SendMessage(WM_COMMAND, ID_CHANNELPROPS);
		break;
	case kTabRoomList:
		ActivateWindow(doc);
		if (frame) frame->SendMessage(WM_COMMAND, ID_CHATROOM_LIST);
		break;
	case kTabLeave:
		if (frame) frame->SendMessage(WM_COMMAND, ID_SESSION_LEAVE);
		break;
	case kTabCloseOthers:
	{
		CPtrList leave;
		for (int i = 0; i < GetItemCount(); i++)
		{
			CChatDoc* other = bar->GetTabDoc(i);
			if (other && other != doc && !other->m_bStatusView && other->m_pConn == doc->m_pConn)
				leave.AddTail(other);
		}
		for (POSITION pos = leave.GetHeadPosition(); pos; )
		{
			CChatDoc* other = (CChatDoc*) leave.GetNext(pos);
			if (CFrameWnd* otherFrame = other->m_client ? other->m_client->GetParentFrame() : NULL)
				otherFrame->SendMessage(WM_COMMAND, ID_SESSION_LEAVE);
		}
		ActivateWindow(doc);
		break;
	}
	}
}

/////////////////////////////////////////////////////////////////////////////
// A room in a window of its own
//
// The room's frame moves, as it is, out of the main window into a window
// owned by it: the room's views and the code that works with them do not
// change, and the main window's menus and shortcut keys still reach it.

extern CChildFrame* g_pNotedFrame;

namespace {

const UINT kReattachCommand = 0x0110;		// on the window menu
int g_tabsMoving = 0;			// DetachTab and ReattachTab may restore a frame
const UINT WM_TEAROFF_REATTACH = WM_APP + 0x3A1;

class CTearOffWnd : public CWnd
{
public:
	CChildFrame*	m_child;
	HWND			m_hwndFocus;
	bool			m_bOverTabs;
	bool			m_bMoving;

	CTearOffWnd() : m_child(NULL), m_hwndFocus(NULL), m_bOverTabs(false), m_bMoving(false) {}

protected:
	virtual void PostNcDestroy() { delete this; }
	virtual BOOL OnCommand(WPARAM wParam, LPARAM lParam);
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg void OnActivate(UINT nState, CWnd* pWndOther, BOOL bMinimized);
	afx_msg void OnClose();
	afx_msg void OnSysCommand(UINT nID, LPARAM lParam);
	afx_msg void OnEnterSizeMove();
	afx_msg void OnMoving(UINT nSide, LPRECT rect);
	afx_msg void OnExitSizeMove();
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	afx_msg LRESULT OnReattach(WPARAM, LPARAM);
	DECLARE_MESSAGE_MAP()
	void ShowDropHint(bool over);
};

BEGIN_MESSAGE_MAP(CTearOffWnd, CWnd)
	ON_WM_SIZE()
	ON_WM_ACTIVATE()
	ON_WM_CLOSE()
	ON_WM_SYSCOMMAND()
	ON_WM_ENTERSIZEMOVE()
	ON_WM_MOVING()
	ON_WM_EXITSIZEMOVE()
	ON_WM_ERASEBKGND()
	ON_MESSAGE(WM_TEAROFF_REATTACH, OnReattach)
END_MESSAGE_MAP()

// A command check that only notes whether the command is enabled.
class CEnabledCheck : public CCmdUI
{
public:
	BOOL m_bOn;
	CEnabledCheck() : m_bOn(TRUE) {}
	virtual void Enable(BOOL bOn) { m_bOn = bOn; m_bEnableChanged = TRUE; }
	virtual void SetCheck(int) {}
	virtual void SetRadio(BOOL) {}
	virtual void SetText(LPCTSTR) {}
};

// Shortcut keys and window-menu commands: the room first, then the main window.
BOOL CTearOffWnd::OnCommand(WPARAM wParam, LPARAM lParam)
{
	const UINT id = LOWORD(wParam);
	if (m_child && lParam == 0)
	{
		if (g_pNotedFrame != m_child)
			m_child->NoteActive();
		CEnabledCheck state;
		state.m_nID = id;
		if (m_child->OnCmdMsg(id, CN_UPDATE_COMMAND_UI, &state, NULL) && !state.m_bOn)
			return TRUE;
		if (m_child->OnCmdMsg(id, CN_COMMAND, NULL, NULL))
			return TRUE;
	}
	if (CWnd* main = AfxGetMainWnd())
		main->SendMessage(WM_COMMAND, wParam, lParam);
	return TRUE;
}

BOOL CTearOffWnd::OnEraseBkgnd(CDC* pDC)
{
	CRect rect;
	GetClientRect(&rect);
	pDC->FillSolidRect(rect, ui::Face());
	return TRUE;
}

void CTearOffWnd::OnSize(UINT nType, int cx, int cy)
{
	CWnd::OnSize(nType, cx, cy);
	if (m_child && nType != SIZE_MINIMIZED)
		m_child->SetWindowPos(NULL, 0, 0, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

void CTearOffWnd::OnActivate(UINT nState, CWnd* pWndOther, BOOL bMinimized)
{
	CWnd::OnActivate(nState, pWndOther, bMinimized);
	if (!m_child)
		return;
	if (nState == WA_INACTIVE)
	{
		HWND focus = ::GetFocus();
		if (focus && ::IsChild(m_hWnd, focus))
			m_hwndFocus = focus;
		return;
	}
	if (g_pNotedFrame != m_child)
		m_child->NoteActive();
	if (!bMinimized)
	{
		if (m_hwndFocus && ::IsWindow(m_hwndFocus) && ::IsChild(m_hWnd, m_hwndFocus))
			::SetFocus(m_hwndFocus);
		else if (CView* view = m_child->GetActiveView())
			view->SetFocus();
	}
}

void CTearOffWnd::OnClose()
{
	if (!m_child)
	{
		DestroyWindow();
		return;
	}
	CView* view = m_child->GetActiveView();
	CChatDoc* doc = view ? (CChatDoc*) view->GetDocument() : NULL;
	if (doc && doc->m_bStatusView)
		ReattachTab(m_child, TRUE);		// a server's status window is never closed
	else
		m_child->SendMessage(WM_CLOSE);	// leaves the room; the frame comes back to be closed
}

void CTearOffWnd::OnSysCommand(UINT nID, LPARAM lParam)
{
	if ((nID & 0xFFF0) == kReattachCommand)
	{
		PostMessage(WM_TEAROFF_REATTACH);
		return;
	}
	CWnd::OnSysCommand(nID, lParam);
}

// Where a window can be dropped to become a tab again: the main window's tab bar.
bool OverTabBar(CPoint screen)
{
	CWnd* main = AfxGetMainWnd();
	CTabBar* bar = GetTabBar();
	if (!main || !bar || !bar->GetSafeHwnd() || main->IsIconic() || !main->IsWindowVisible())
		return false;
	CRect rect;
	bar->GetWindowRect(&rect);
	rect.InflateRect(0, DpiScale(10));
	return rect.PtInRect(screen) != FALSE;
}

void CTearOffWnd::ShowDropHint(bool over)
{
	if (over == m_bOverTabs)
		return;
	m_bOverTabs = over;
	// The window turns see-through while letting go would make it a tab.
	if (over)
	{
		ModifyStyleEx(0, WS_EX_LAYERED);
		::SetLayeredWindowAttributes(m_hWnd, 0, 150, LWA_ALPHA);
	}
	else
		ModifyStyleEx(WS_EX_LAYERED, 0);
}

void CTearOffWnd::OnEnterSizeMove()
{
	m_bMoving = true;
	CWnd::OnEnterSizeMove();
}

void CTearOffWnd::OnMoving(UINT nSide, LPRECT rect)
{
	CWnd::OnMoving(nSide, rect);
	CPoint cursor;
	::GetCursorPos(&cursor);
	ShowDropHint(OverTabBar(cursor));
}

void CTearOffWnd::OnExitSizeMove()
{
	CWnd::OnExitSizeMove();
	m_bMoving = false;
	const bool drop = m_bOverTabs;
	ShowDropHint(false);
	if (drop)
		PostMessage(WM_TEAROFF_REATTACH);
}

LRESULT CTearOffWnd::OnReattach(WPARAM, LPARAM)
{
	if (m_child)
		ReattachTab(m_child, TRUE);
	return 0;
}

CMDIFrameWnd* MainFrame()
{
	return DYNAMIC_DOWNCAST(CMDIFrameWnd, AfxGetMainWnd());
}

} // namespace

BOOL DetachTab(CChatDoc *pDoc, CPoint ptScreen, BOOL bFollowMouse)
{
	CMDIFrameWnd* main = MainFrame();
	CFrameWnd* frame = pDoc && pDoc->m_client ? pDoc->m_client->GetParentFrame() : NULL;
	CChildFrame* child = DYNAMIC_DOWNCAST(CChildFrame, frame);
	if (!main || !child || child->m_hwndTearOff || theApp.m_bEmbedded)
		return FALSE;
	CTabBar* bar = GetTabBar();
	if (!bar || bar->m_tabCtrl.GetItemCount() < 2)
		return FALSE;		// the main window keeps one tab, to drop windows back onto
	const HWND client = main->m_hWndMDIClient;
	if (::GetParent(child->m_hWnd) != client)
		return FALSE;

	// The window: two-thirds the size of the room's place in the main window,
	// with its title under the mouse.
	CRect area;
	::GetClientRect(client, &area);
	const int width = max(DpiScale(520), area.Width() * 2 / 3);
	const int height = max(DpiScale(380), area.Height() * 2 / 3);
	CRect place(CPoint(ptScreen.x - DpiScale(120), ptScreen.y - DpiScale(16)), CSize(width, height));
	HMONITOR monitor = ::MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONEAREST);
	MONITORINFO info = { sizeof(info) };
	if (::GetMonitorInfo(monitor, &info))
	{
		const CRect work(info.rcWork);
		if (place.right > work.right) place.OffsetRect(work.right - place.right, 0);
		if (place.bottom > work.bottom) place.OffsetRect(0, work.bottom - place.bottom);
		if (place.left < work.left) place.OffsetRect(work.left - place.left, 0);
		if (place.top < work.top) place.OffsetRect(0, work.top - place.top);
	}

	const CString name = pDoc->GetTitle() + " - Comic Chat";
	CTearOffWnd* host = new CTearOffWnd;
	const CString cls = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(NULL, IDC_ARROW), NULL, main->GetIcon(TRUE));
	// Owned by the main window, which is how the room's frame still finds it.
	if (!host->CreateEx(WS_EX_APPWINDOW, cls, name,
	                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN,
	                    place, main, 0))
	{
		delete host;
		return FALSE;
	}
	// The program's icon, and the title bar and backdrop the main window has.
	const HICON bigIcon = (HICON) ::LoadImage(AfxGetResourceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME), IMAGE_ICON,
	                                          ::GetSystemMetrics(SM_CXICON), ::GetSystemMetrics(SM_CYICON), LR_SHARED);
	const HICON smallIcon = (HICON) ::LoadImage(AfxGetResourceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME), IMAGE_ICON,
	                                            ::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON), LR_SHARED);
	host->SetIcon(bigIcon ? bigIcon : main->GetIcon(TRUE), TRUE);
	host->SetIcon(smallIcon ? smallIcon : main->GetIcon(FALSE), FALSE);
	ui::ThemeFrame(host->m_hWnd);
	if (CMenu* system = host->GetSystemMenu(FALSE))
	{
		system->InsertMenu(0, MF_BYPOSITION | MF_STRING, kReattachCommand, "Move Back to &Main Window");
		system->InsertMenu(1, MF_BYPOSITION | MF_SEPARATOR);
	}

	// Its tab goes, and the main window shows the tab beside it.
	child->m_hwndTearOff = host->m_hWnd;
	CChatDoc* next = NULL;
	if (bar)
	{
		const int tab = bar->FindTabNum(pDoc);
		if (tab >= 0)
		{
			bar->DelMDITab(tab);
			const int count = bar->m_tabCtrl.GetItemCount();
			if (count > 0)
				next = bar->GetTabDoc(min(tab, count - 1));
		}
	}
	g_tabsMoving++;
	BOOL maximized = FALSE;
	const HWND active = (HWND) ::SendMessage(client, WM_MDIGETACTIVE, 0, (LPARAM) &maximized);
	if (active == child->m_hWnd)
	{
		if (maximized)
			::SendMessage(client, WM_MDIRESTORE, (WPARAM) child->m_hWnd, 0);
		CFrameWnd* nextFrame = next && next->m_client ? next->m_client->GetParentFrame() : NULL;
		if (nextFrame)
		{
			::SendMessage(client, WM_MDIACTIVATE, (WPARAM) nextFrame->m_hWnd, 0);
			if (maximized || (theApp.m_flags1 & F1_MAXMDI))
				::SendMessage(client, WM_MDIMAXIMIZE, (WPARAM) nextFrame->m_hWnd, 0);
		}
		if (maximized)
			SetFlag(theApp.m_flags1, F1_MAXMDI, TRUE);	// restoring it to leave was not a choice
	}

	// The room's frame moves in, without its own caption and edges.
	child->m_dwMdiStyle = child->GetStyle();
	child->m_dwMdiExStyle = child->GetExStyle();
	::SetWindowLong(child->m_hWnd, GWL_STYLE,
	                (child->m_dwMdiStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
	                                         WS_MAXIMIZE | WS_MINIMIZE | WS_BORDER | WS_DLGFRAME | WS_VISIBLE)) |
	                WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
	::SetWindowLong(child->m_hWnd, GWL_EXSTYLE,
	                child->m_dwMdiExStyle & ~(WS_EX_MDICHILD | WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME));
	host->m_child = child;
	::SetParent(child->m_hWnd, host->m_hWnd);
	g_tabsMoving--;
	CRect inside;
	host->GetClientRect(&inside);
	child->SetWindowPos(NULL, 0, 0, inside.Width(), inside.Height(),
	                    SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);

	host->ShowWindow(SW_SHOW);
	host->SetForegroundWindow();
	child->NoteActive();
	if (bFollowMouse && (::GetKeyState(VK_LBUTTON) & 0x8000))
	{
		// Go on dragging: the window follows the mouse until it is let go.
		::ReleaseCapture();
		host->SendMessage(WM_SYSCOMMAND, SC_MOVE | HTCAPTION, MAKELPARAM(ptScreen.x, ptScreen.y));
	}
	return TRUE;
}

void ReattachTab(CChildFrame *pFrame, BOOL bShow)
{
	if (!pFrame || !pFrame->m_hwndTearOff)
		return;
	CMDIFrameWnd* main = MainFrame();
	const HWND hostWnd = pFrame->m_hwndTearOff;
	CTearOffWnd* host = (CTearOffWnd*) CWnd::FromHandlePermanent(hostWnd);
	if (host)
		host->m_child = NULL;
	g_tabsMoving++;
	if (main)
	{
		const HWND client = main->m_hWndMDIClient;
		// Maximized if the tabs are; noted before anything here can change it.
		BOOL maxed = FALSE;
		CWnd* front = main->MDIGetActive(&maxed);
		const BOOL max = maxed || (theApp.m_flags1 & F1_MAXMDI) != 0;
		::ShowWindow(pFrame->m_hWnd, SW_HIDE);
		::SetParent(pFrame->m_hWnd, client);
		::SetWindowLong(pFrame->m_hWnd, GWL_STYLE, pFrame->m_dwMdiStyle & ~(WS_VISIBLE | WS_MAXIMIZE | WS_MINIMIZE));
		::SetWindowLong(pFrame->m_hWnd, GWL_EXSTYLE, pFrame->m_dwMdiExStyle);
		pFrame->m_hwndTearOff = NULL;
		CRect area;
		::GetClientRect(client, &area);
		pFrame->SetWindowPos(NULL, 0, 0, area.Width(), area.Height(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		if (bShow)
		{
			// Back as a tab, and the one in front. Showing it may note that it
			// isn't maximized yet; keep the setting.
			pFrame->ShowWindow(SW_SHOW);
			::SendMessage(client, WM_MDIACTIVATE, (WPARAM) pFrame->m_hWnd, 0);
			if (max)
				::SendMessage(client, WM_MDIMAXIMIZE, (WPARAM) pFrame->m_hWnd, 0);
			SetFlag(theApp.m_flags1, F1_MAXMDI, max);
			pFrame->NoteActive();
			main->SetForegroundWindow();
		}
		else if (maxed && front && ::IsWindow(front->m_hWnd))
		{
			// Only passing through on its way out: the tab in front stays
			// maximized, as moving this in un-maximized it.
			::SendMessage(client, WM_MDIMAXIMIZE, (WPARAM) front->m_hWnd, 0);
			SetFlag(theApp.m_flags1, F1_MAXMDI, TRUE);
		}
	}
	else
		pFrame->m_hwndTearOff = NULL;
	g_tabsMoving--;
	if (host)
		host->DestroyWindow();
	else if (::IsWindow(hostWnd))
		::DestroyWindow(hostWnd);
}

BOOL TabsMoving()
{
	return g_tabsMoving > 0;
}

// Every room and status window, wherever it is.
static void AllChatDocs(CArray<CChatDoc*, CChatDoc*>& docs)
{
	CWinApp* app = AfxGetApp();
	POSITION tpos = app->GetFirstDocTemplatePosition();
	while (tpos)
	{
		CDocTemplate* tmpl = app->GetNextDocTemplate(tpos);
		POSITION dpos = tmpl->GetFirstDocPosition();
		while (dpos)
		{
			CDocument* doc = tmpl->GetNextDoc(dpos);
			if (doc && doc->IsKindOf(RUNTIME_CLASS(CChatDoc)))
				docs.Add((CChatDoc*) doc);
		}
	}
}

static CChildFrame* FrameOf(CChatDoc* doc)
{
	CFrameWnd* frame = doc && doc->m_client ? doc->m_client->GetParentFrame() : NULL;
	return DYNAMIC_DOWNCAST(CChildFrame, frame);
}

// Brings a room to the front, as a tab or as its own window.
static void ShowRoom(CChatDoc* doc)
{
	CChildFrame* frame = FrameOf(doc);
	if (!frame)
		return;
	if (frame->m_hwndTearOff)
	{
		if (::IsIconic(frame->m_hwndTearOff))
			::ShowWindow(frame->m_hwndTearOff, SW_RESTORE);
		::SetForegroundWindow(frame->m_hwndTearOff);
		return;
	}
	ActivateWindow(doc);
	if (CMDIFrameWnd* main = MainFrame())
	{
		if (main->IsIconic())
			main->ShowWindow(SW_RESTORE);
		main->SetForegroundWindow();
	}
}

void NextTab(int step)
{
	CTabBar* bar = GetTabBar();
	if (!bar || !bar->GetSafeHwnd())
		return;
	const int count = bar->m_tabCtrl.GetItemCount();
	if (count < 1)
		return;
	// From a room in its own window, the tab in front of the main window.
	const CChildFrame* noted = g_pNotedFrame;
	int sel = bar->m_tabCtrl.GetCurSel();
	if (sel < 0)
		sel = 0;
	else if (!noted || !noted->m_hwndTearOff)
		sel = (sel + step + count) % count;
	ShowRoom(bar->GetTabDoc(sel));
}

BOOL CanTearOffCurrent()
{
	CTabBar* bar = GetTabBar();
	CChildFrame* frame = FrameOf(GetChatDoc());
	return frame && !frame->m_hwndTearOff && bar && bar->GetSafeHwnd() &&
	       bar->m_tabCtrl.GetItemCount() > 1 && !theApp.m_bEmbedded;
}

void TearOffCurrent()
{
	CMDIFrameWnd* main = MainFrame();
	if (!main || !CanTearOffCurrent())
		return;
	// The new window lands over the main window's rooms, a little in.
	CPoint at(DpiScale(160), DpiScale(48));
	::ClientToScreen(main->m_hWndMDIClient, &at);
	DetachTab(GetChatDoc(), at, FALSE);
}

BOOL AnyTornOff()
{
	CArray<CChatDoc*, CChatDoc*> docs;
	AllChatDocs(docs);
	for (int i = 0; i < docs.GetSize(); i++)
	{
		CChildFrame* frame = FrameOf(docs[i]);
		if (frame && frame->m_hwndTearOff)
			return TRUE;
	}
	return FALSE;
}

void ReattachAll()
{
	CArray<CChatDoc*, CChatDoc*> docs;
	AllChatDocs(docs);
	for (int i = 0; i < docs.GetSize(); i++)
	{
		CChildFrame* frame = FrameOf(docs[i]);
		if (frame && frame->m_hwndTearOff)
			ReattachTab(frame, TRUE);
	}
}

static CArray<CChatDoc*, CChatDoc*> g_menuRooms;	// as the Window menu lists them

void FillWindowMenu(CMenu* pPopup)
{
	// After Move All Back to Main Window: a line, then every room.
	int keep = -1;
	for (int i = 0; i < (int) pPopup->GetMenuItemCount(); i++)
		if (pPopup->GetMenuItemID(i) == ID_WINDOW_REATTACHALL)
			keep = i + 1;
	if (keep < 0)
		return;
	while ((int) pPopup->GetMenuItemCount() > keep)
		pPopup->RemoveMenu(keep, MF_BYPOSITION);
	AppendRoomItems(pPopup, TRUE);
}

int AppendRoomItems(CMenu* pPopup, BOOL bSeparator)
{
	g_menuRooms.RemoveAll();

	// The tabs in their order, then the rooms in windows of their own.
	CTabBar* bar = GetTabBar();
	if (bar && bar->GetSafeHwnd())
		for (int i = 0; i < bar->m_tabCtrl.GetItemCount(); i++)
			if (CChatDoc* doc = bar->GetTabDoc(i))
				g_menuRooms.Add(doc);
	CArray<CChatDoc*, CChatDoc*> docs;
	AllChatDocs(docs);
	for (int i = 0; i < docs.GetSize(); i++)
	{
		CChildFrame* frame = FrameOf(docs[i]);
		if (frame && frame->m_hwndTearOff)
			g_menuRooms.Add(docs[i]);
	}
	if (!g_menuRooms.GetSize())
		return 0;
	if (bSeparator)
		pPopup->AppendMenu(MF_SEPARATOR);
	CChatDoc* current = GetChatDoc();
	const int most = ID_WINDOW_ROOM_LAST - ID_WINDOW_ROOM_FIRST + 1;
	for (int i = 0; i < g_menuRooms.GetSize() && i < most; i++)
	{
		CChatDoc* doc = g_menuRooms[i];
		CString title = doc->GetTitle();
		title.Replace("&", "&&");
		CString text;
		if (i < 9)
			text.Format("&%d %s", i + 1, (LPCTSTR) title);
		else
			text = title;
		CChildFrame* frame = FrameOf(doc);
		if (frame && frame->m_hwndTearOff)
			text += "\t(own window)";
		pPopup->AppendMenu(MF_STRING | (doc == current ? MF_CHECKED : 0), ID_WINDOW_ROOM_FIRST + i, text);
	}
	return (int) g_menuRooms.GetSize();
}

void ChooseWindowMenuRoom(UINT nID)
{
	const int index = (int) nID - ID_WINDOW_ROOM_FIRST;
	if (index < 0 || index >= g_menuRooms.GetSize())
		return;
	// Only if it is still open.
	CArray<CChatDoc*, CChatDoc*> docs;
	AllChatDocs(docs);
	for (int i = 0; i < docs.GetSize(); i++)
		if (docs[i] == g_menuRooms[index])
		{
			ShowRoom(docs[i]);
			return;
		}
}

void NoteMainWindowActive()
{
	CMDIFrameWnd* main = MainFrame();
	if (!main || !main->m_hWndMDIClient)
		return;
	CChildFrame* child = DYNAMIC_DOWNCAST(CChildFrame, main->MDIGetActive());
	if (child && child != g_pNotedFrame && !child->m_hwndTearOff)
		child->NoteActive();
}

UINT 
CTabBarTabCtrl::OnGetDlgCode()
{
	UINT nRet = CTabCtrl::OnGetDlgCode ();
	return nRet | DLGC_WANTARROWS | DLGC_WANTTAB | DLGC_WANTCHARS;
}

void 
CTabBarTabCtrl::OnChar(
UINT nChar, 
UINT nRepCnt, 
UINT nFlags)
{
	if (nChar != VK_TAB)
		ForwardToSayWnd(nChar);
}
