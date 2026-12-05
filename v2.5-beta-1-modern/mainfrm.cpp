// MainFrm.cpp : implementation of the CMainFrame class
//

#include "stdafx.h"
#include "chat.h"

#include "userinfo.h"	// required by chatprot.h
#include "chatprot.h"	// for tabbar (required by chatdoc)
#include "ircproto.h"
#include "binddoc.h"	// for tabbar
#include "chatdoc.h"	// for tabbar
#include "tabbar.h"
#include "MainFrm.h"

#include "dib.h"
#include "bbox.h"
#include "pe.h"
#include "avatar.h"
#include "bodycam.h"
#include "ui.h"
#include <afxpriv.h>
#include <uxtheme.h>
#pragma comment(lib, "uxtheme.lib")
#include "memblst.h"
#include "protsupp.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

extern CChatApp theApp;

/////////////////////////////////////////////////////////////////////////////
// CMainFrame

IMPLEMENT_DYNAMIC(CMainFrame, CMDIFrameWnd)

BEGIN_MESSAGE_MAP(CMainFrame, CMDIFrameWnd)
	//{{AFX_MSG_MAP(CMainFrame)
	ON_WM_CREATE()
	ON_COMMAND_EX(ID_VIEW_TOOLBAR, OnBarCheck)
	ON_COMMAND(ID_VIEW_STATUS_BAR, OnViewStatusBar)
    ON_COMMAND(ID_ONYX_DEVICE_REVIEW, OnOnyxDeviceReview)
    ON_COMMAND(ID_ONYX_PROTECTED_ROOM, OnOnyxProtectedRoom)
    ON_COMMAND(ID_ONYX_ROOM_CALL, OnOnyxRoomCall)
    ON_UPDATE_COMMAND_UI(ID_ONYX_ROOM_CALL, OnUpdateOnyxRoomCall)
    ON_UPDATE_COMMAND_UI(ID_ONYX_PROTECTED_ROOM, OnUpdateOnyxDeviceReview)
    ON_UPDATE_COMMAND_UI(ID_ONYX_DEVICE_REVIEW, OnUpdateOnyxDeviceReview)
	ON_UPDATE_COMMAND_UI(ID_VIEW_STATUS_BAR, OnUpdateViewStatusBar)
	ON_UPDATE_COMMAND_UI(ID_FILE_PRINT_PREVIEW, OnUpdateFilePrintPreview)
	ON_WM_TIMER()
	ON_COMMAND_EX(ID_WINDOW_TILE_HORZ, OnMDIWindowCmd)
	ON_COMMAND_EX(ID_WINDOW_TILE_VERT, OnMDIWindowCmd)
	ON_COMMAND(ID_WINDOW_TILE_AUTO, OnWindowTileAuto)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_TILE_AUTO, OnUpdateWindowTileAuto)
	ON_WM_SIZE()
	ON_WM_QUERYNEWPALETTE()
	ON_WM_PALETTECHANGED()
	ON_WM_SYSCOLORCHANGE()
	ON_WM_MENUSELECT()
	//}}AFX_MSG_MAP
	ON_WM_CLOSE()
	ON_MESSAGE(WM_HIDE_CHILD_MENU, OnHideChildMenu)
//	ON_MESSAGE(WM_SETMESSAGESTRING, OnSetMessageString)
END_MESSAGE_MAP()

// A maximized room window puts its own icon at the left of the menu bar and
// its own minimize, restore and close buttons at the right. The rooms are
// already tabs, so those only look like a second window: take them out.
// (Windows checks for them before it removes them itself, and Ctrl+F4 still
// closes a room.)
void CMainFrame::HideChildMenuControls()
{
	BOOL bMaximized = FALSE;
	CMDIChildWnd* pChild = MDIGetActive(&bMaximized);
	HMENU hMenu = ::GetMenu(m_hWnd);
	if (!pChild || !bMaximized || !hMenu)
		return;

	bool bChanged = false;
	HMENU hSysMenu = ::GetSystemMenu(pChild->m_hWnd, FALSE);
	if (hSysMenu && ::GetMenuItemCount(hMenu) > 0 && ::GetSubMenu(hMenu, 0) == hSysMenu)
	{
		::RemoveMenu(hMenu, 0, MF_BYPOSITION);		// not DeleteMenu: the system menu stays the room's
		bChanged = true;
	}
	for (int i = ::GetMenuItemCount(hMenu) - 1; i >= 0; i--)
	{
		const UINT id = ::GetMenuItemID(hMenu, i);
		if (id == SC_MINIMIZE || id == SC_RESTORE || id == SC_CLOSE)
		{
			::RemoveMenu(hMenu, i, MF_BYPOSITION);
			bChanged = true;
		}
	}
	if (bChanged)
		DrawMenuBar();
}

void CMainFrame::OnUpdateFrameMenu(HMENU hMenuAlt)
{
	CMDIFrameWnd::OnUpdateFrameMenu(hMenuAlt);
	HideChildMenuControls();
}

LRESULT CMainFrame::OnHideChildMenu(WPARAM, LPARAM)
{
	HideChildMenuControls();
	return 0;
}

static UINT indicators[] =
{
	ID_SEPARATOR,           // connected/disconnected
	ID_SEPARATOR			// # users
};

/////////////////////////////////////////////////////////////////////////////
// CMainFrame construction/destruction

CMainFrame::CMainFrame()
{
	// TODO: add member initialization code here
//		_CrtSetBreakAlloc(399);


	m_bOleShuttingDown = FALSE;


}

CMainFrame::~CMainFrame()
{
}

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	g_screenDpi = ChatWindowDpi(m_hWnd);
	RefreshMemberImages();
	if (CMDIFrameWnd::OnCreate(lpCreateStruct) == -1)
		return -1;
	
	cui.m_pvFrameWnd = this;					// save this away for later use

	if (!m_wndToolBar.Create(this, theApp.m_bDoCB32))
	{
		TRACE0("Failed to create toolbar\n");
		return -1;      // fail to create
	}

	cui.m_pvToolBarWnd = &m_wndToolBar;
	if (!(theApp.m_iShowBars & SB_TOOLBAR_ANY)) m_wndToolBar.ShowWindow(SW_HIDE);

//  Create our own status bar so that we can configure the panes
	if (!m_wndStatusBar.Create(this) ||
//	if (!m_wndStatusBar.Create(this,WS_CHILD | WS_VISIBLE | CBRS_BOTTOM,ID_CCHAT_STATUSBAR) ||
		!m_wndStatusBar.SetIndicators(indicators,
		  sizeof(indicators)/sizeof(UINT)))
	{
		TRACE0("Failed to create status bar\n");
		return -1;      // fail to create
	}

	cui.m_pvStatusBarWnd = &m_wndStatusBar;
	if (!(theApp.m_iShowBars & SB_STATUSBAR)) m_wndStatusBar.ShowWindow(SW_HIDE);

	RefreshStatusBar();
//	SetFont(&theApp.m_fontGui);					// doesn't seem to work for title bar.  Why?

	UINT	nID;
	UINT	nStyle;
	int		cxWidth;
	CString	strWidth;

	strWidth.LoadString(IDS_MEMBER_COUNT_WIDTH);
	m_wndStatusBar.GetPaneInfo(1, nID, nStyle, cxWidth);
	m_wndStatusBar.SetPaneInfo(1, nID, nStyle | SBPS_NOBORDERS, DpiScale(atoi(strWidth) + 14));

	EnableDocking(CBRS_ALIGN_ANY);

	if ((m_wndToolBar.GetStyle () & WS_VISIBLE) != 0)
	{
		CControlBar * pBar = GetControlBar (AFX_IDW_DOCKBAR_TOP);
		if (pBar != NULL)
		{
			pBar->SetBarStyle (pBar->GetBarStyle () & ~CBRS_BORDER_ANY);
		}
	}

	CString tabTitle;
	tabTitle.LoadString(IDS_TABTITLE);
	if (!m_wndTabBar.Create(NULL, tabTitle, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
				CRect(0, 0, 100, 100), this, 81)) {
		TRACE0("Failed to create tabbar\n");
		return -1;      // fail to create
	}

	m_wndTabBar.SetBarStyle((m_wndTabBar.GetBarStyle() | CBRS_SIZE_DYNAMIC) & ~(CBRS_BORDER_TOP | CBRS_BORDER_BOTTOM | CBRS_BORDER_LEFT | CBRS_BORDER_RIGHT));
	m_wndTabBar.EnableDocking(CBRS_ALIGN_TOP | CBRS_ALIGN_BOTTOM);
	DockControlBar(&m_wndTabBar, AFX_IDW_DOCKBAR_TOP);
	cui.m_pvTabBar = &m_wndTabBar;
	if (theApp.m_bDoCB32 || !(theApp.m_flags1 & F1_SHOWTABBAR)) m_wndTabBar.ShowWindow(SW_HIDE);

	return 0;
}

BOOL CMainFrame::PreCreateWindow(CREATESTRUCT& cs)
{
	// TODO: Modify the Window class or styles here by modifying
	//  the CREATESTRUCT cs
	if (theApp.m_cxFrame && theApp.m_cyFrame) {
		// ShankuN 6/2/98
		// Make sure window is visible.

		CRect rect (theApp.m_xFrame, theApp.m_yFrame, 
				theApp.m_xFrame + theApp.m_cxFrame, theApp.m_yFrame + theApp.m_cyFrame);
		MakeRectVisibleOnScreen (&rect);

		// Use the adjusted rect for BOTH position and size: MakeRectVisibleOnScreen
		// may have shrunk an oversized (e.g. stale, different-DPI) placement to fit
		// the work area.
		cs.x = rect.left;
		cs.y = rect.top;
		cs.cx = rect.Width();
		cs.cy = rect.Height();
		// note: maximization setting happens in CChatApp.InitInstance
	}

	return CMDIFrameWnd::PreCreateWindow(cs);
}

// Save user settings (fonts, colors, panel layout, ...) at frame close, BEFORE
// the window teardown. On a modern DEBUG build that teardown can trip framework
// assertions that prevent CChatApp::ExitInstance (the original save point) from
// running; saving here guarantees the settings persist either way. Harmless and
// idempotent in Release, where ExitInstance also runs normally.
void CMainFrame::OnClose()
{
	theApp.SaveToReg(FALSE /*bShort*/);
	CMDIFrameWnd::OnClose();
}





void CMainFrame::RefreshStatusBar()
{
    if (!m_wndStatusBar.GetSafeHwnd()) return;
    LOGFONT font = {};
    font.lfHeight = -DpiScale(13);
    font.lfWeight = FW_NORMAL;
    font.lfCharSet = DEFAULT_CHARSET;
    lstrcpyn(font.lfFaceName, _T("Segoe UI"), LF_FACESIZE);
    CFont updated;
    if (updated.CreateFontIndirect(&font)) {
        m_wndStatusBar.SetFont(&updated);
        m_statusFont.DeleteObject();
        m_statusFont.Attach(updated.Detach());
    }
    HIGHCONTRAST contrast = { sizeof(contrast) };
    const bool high = SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
        && (contrast.dwFlags & HCF_HIGHCONTRASTON);
    ::SetWindowTheme(m_wndStatusBar.GetSafeHwnd(), high ? NULL : L"", high ? NULL : L"");
    m_wndStatusBar.SendMessage(SB_SETBKCOLOR, 0, ToolbarPaper());
    m_wndStatusBar.SendMessage(SB_SETMINHEIGHT, DpiScale(24));
    m_wndStatusBar.SetBorders(DpiScale(8), DpiScale(2), DpiScale(8), DpiScale(2));
    m_wndStatusBar.SetPaneStyle(0, m_wndStatusBar.GetPaneStyle(0) | SBPS_NOBORDERS);
    UINT id, style;
    int width;
    m_wndStatusBar.GetPaneInfo(1, id, style, width);
    CString originalWidth;
    originalWidth.LoadString(IDS_MEMBER_COUNT_WIDTH);
    m_wndStatusBar.SetPaneInfo(1,id,style | SBPS_NOBORDERS,DpiScale(atoi(originalWidth)+14));
}

LRESULT CMainFrame::WindowProc( UINT message, WPARAM wParam, LPARAM lParam )
// This is a debug hook for catching a really weird condtion that was occuring before
// I fixed the UIActivate... handshaking with XCChat. I left it in here just for 
// informations sake if it happens again. This function and the simular ones in 
// mainfrm.cpp can probably be removed at some point down the road.
//
// This is only active after CDocObjectServerDoc::XDocOleObject::Close has been called 
// for DEBUG builds. The rest of the time it just passes everything
{

    if (message == WM_DPICHANGED && LOWORD(wParam) && lParam) {
        const int oldDpi = g_screenDpi;
        g_screenDpi = LOWORD(wParam);
        const RECT suggested = *reinterpret_cast<const RECT*>(lParam);
        RefreshMemberImages();
        SendMessageToDescendants(WM_CHAT_DPI_CHANGED, g_screenDpi, oldDpi, TRUE, TRUE);
        RefreshStatusBar();
        SetWindowPos(NULL, suggested.left, suggested.top, suggested.right-suggested.left,
                     suggested.bottom-suggested.top, SWP_NOACTIVATE | SWP_NOZORDER);
        CRect client;
        GetClientRect(&client);
        m_wndToolBar.FitArtwork(client.Width());
        RecalcLayout();
        RedrawWindow(NULL,NULL,RDW_INVALIDATE | RDW_ALLCHILDREN);
        return 0;
    }
    if (message == WM_SYSCOLORCHANGE || message == WM_SETTINGCHANGE)
        RefreshStatusBar();

    // are we shuting down an embedded server?
	if( g_bOleShuttingDown )
	{
		HWND hwndActive;
		HWND hwndMDI = m_hWndMDIClient;
		if( hwndMDI != NULL )
		{
			hwndActive = (HWND)::SendMessage( hwndMDI, WM_MDIGETACTIVE, 0, NULL );
			if (hwndActive != NULL && !IsWindow( hwndActive ))
			{
				TRACE1( "BAD MDI CLIENT ACTIVE WINDOW HANDLE %x\n", hwndActive );
				::SendMessage (hwndMDI, WM_MDIACTIVATE, 0, 0);
			}
		}
	}

	// pass message on to MFC
	return( CMDIFrameWnd::WindowProc( message, wParam, lParam ) );
}




BOOL  CMainFrame::PreTranslateMessage( MSG* pMsg )
// This is a debug hook for catching a really weird condtion that was occuring before
// I fixed the UIActivate... handshaking with XCChat. I left it in here just for 
// informations sake if it happens again. This function and the simular ones in 
// mainfrm.cpp can probably be removed at some point down the road.
//
// This is only active after CDocObjectServerDoc::XDocOleObject::Close has been called 
// for DEBUG builds. The rest of the time it just passes everything
{

	// are we shuting down an embedded server?
	if( g_bOleShuttingDown )
	{

		HWND hwndActive;
		HWND hwndMDI = m_hWndMDIClient;
		if( hwndMDI != NULL )
		{
			hwndActive = (HWND)::SendMessage( hwndMDI, WM_MDIGETACTIVE, 0, NULL );
			if (hwndActive != NULL && !IsWindow( hwndActive ))
			{
				TRACE1( "BAD MDI CLIENT ACTIVE WINDOW HANDLE %x\n", hwndActive );
				::SendMessage (hwndMDI, WM_MDIACTIVATE, 0, 0);
			}
		}
	}

	// pass message on to MFC
	return( CMDIFrameWnd::PreTranslateMessage( pMsg ) );
}



/////////////////////////////////////////////////////////////////////////////
// CMainFrame diagnostics

#ifdef _DEBUG
void CMainFrame::AssertValid() const
{
	CMDIFrameWnd::AssertValid();
}

void CMainFrame::Dump(CDumpContext& dc) const
{
	CMDIFrameWnd::Dump(dc);
}

#endif //_DEBUG

/////////////////////////////////////////////////////////////////////////////
// CMainFrame message handlers


void CMainFrame::OnViewStatusBar() 
{
	m_wndStatusBar.ShowWindow((m_wndStatusBar.GetStyle() & WS_VISIBLE)==0);
	RecalcLayout();
}

void CMainFrame::OnUpdateViewStatusBar(CCmdUI* pCmdUI) 
{
	pCmdUI->SetCheck((m_wndStatusBar.GetStyle() & WS_VISIBLE)!=0);
}


void CMainFrame::OnUpdateFilePrintPreview(CCmdUI* pCmdUI) 
{
	pCmdUI->Enable(FALSE);
}


void CMainFrame::OnMenuSelect(UINT nItemID, UINT nFlags, HMENU hSysMenu)
{
	if (ID_MACRO_A1 <= nItemID && ID_MACRO_A9 >= nItemID)
		SetMessageText(ID_MACRO_A0);
	else
		CMDIFrameWnd::OnMenuSelect(nItemID, nFlags, hSysMenu);
}


void CMainFrame::GetMessageString( UINT nID, CString& rMessage ) const {
	if (nID == AFX_IDS_IDLEMESSAGE)
		rMessage = theApp.m_strStatusPane[0];
	else CMDIFrameWnd::GetMessageString(nID, rMessage);
}


void CMainFrame::OnOnyxProtectedRoom() {
    serverConn.ShowProtectedRoom(this, currentRoom ? static_cast<LPCSTR>(currentRoom->m_strChannel) : "");
}
void CMainFrame::OnOnyxRoomCall() {
    if (!serverConn.ShowRoomCall(this, currentRoom ? static_cast<LPCSTR>(currentRoom->m_strChannel) : ""))
        SetMessageText("Room calls require a joined Onyx room with verified TLS, a signed-in account and a room "
                       "policy permitting unencrypted media.");
}
void CMainFrame::OnUpdateOnyxRoomCall(CCmdUI* ui) {
    ui->Enable(currentRoom && serverConn.CanCall(currentRoom->m_strChannel));
}
void CMainFrame::OnOnyxDeviceReview() {
    serverConn.ShowDeviceReview(this);
}
void CMainFrame::OnUpdateOnyxDeviceReview(CCmdUI* ui) {
    ui->Enable(serverConn.CanReviewDevices());
}

void CMainFrame::OnTimer(UINT_PTR nIDEvent)
{
	void OnEaster();

	switch (nIDEvent)
	{
	case g_uNotifsDaemonTimer:
		theApp.m_dynaNotifs.OnNotifsDaemonTimer();
		break;
	case g_uRulesDaemonTimer:
		theApp.m_dynaRules.OnRulesDaemonTimer();
		break;
	case g_uDelayedRulesTimer:
		theApp.m_delayedRules.bExecuteActions();
		break;
	case ID_CONNECT_TRY:
		theApp.ContinueConnection ();
		break;
	case ID_ONYX_DEVICE_POLL:
        serverConn.PollDeviceReview();
        break;
    case ID_SASL_TIMEOUT:
        serverConn.AccountTimeout();
        break;
    case ID_SECOND_FACTOR:
        KillTimer(ID_SECOND_FACTOR);
        serverConn.PromptSecondFactor();
        break;
    case ID_ARMOR_HANDSHAKE:
        serverConn.TlsTimeout();
        break;
    case ID_ISIRCXTIMEOUT:
		theApp.IsIrcXTimeout();
		break;
	case EASTER_TIMER:
		OnEaster();
		break;
	}

	CMDIFrameWnd::OnTimer(nIDEvent);
}

BOOL CMainFrame::OnBarCheck(UINT nID)
{
	if (nID == ID_VIEW_TOOLBAR)
	{
		GetToolBar ()->ToggleBar (CHAT_TOOLBAR_WHOLE);
		return TRUE;
	}
	else
	{
		return CFrameWnd::OnBarCheck (nID);
	}
}

BOOL
CMainFrame::OnMDIWindowCmd(
UINT nID)
{
	// Let CMDIFrameWnd's implementation tile the window.
	BOOL b = CMDIFrameWnd::OnMDIWindowCmd (nID);
	// We just need to know what the user's last tiling option was.
	switch (nID)
	{
		case ID_WINDOW_TILE_HORZ:
			theApp.m_flags0 &= ~F0_AUTOARRANGEISVERT;
			break;
		case ID_WINDOW_TILE_VERT:
			theApp.m_flags0 |= F0_AUTOARRANGEISVERT;
			break;
	}
	return b;
}

void
CMainFrame::OnWindowTileAuto()
{
	theApp.m_flags0 ^= F0_AUTOARRANGEWNDS;
	AutoArrangeWindows ();	// Auto arrange if we turned the option on.
}

void
CMainFrame::OnUpdateWindowTileAuto(
CCmdUI* pCmdUI)
{
	pCmdUI->SetCheck ((theApp.m_flags0 & F0_AUTOARRANGEWNDS) != 0);
}

void 
CMainFrame::AutoArrangeWindows()
{
	if ((theApp.m_flags0 & F0_AUTOARRANGEWNDS) != 0)
	{
		PostMessage (WM_COMMAND, 
			((theApp.m_flags0 & F0_AUTOARRANGEISVERT) != 0) ? ID_WINDOW_TILE_VERT : ID_WINDOW_TILE_HORZ);
	}
}

void 
CMainFrame::OnSize(
UINT type, 
int cx, 
int cy)
{
	CMDIFrameWnd::OnSize (type, cx, cy);
	if (type != SIZE_MINIMIZED) m_wndToolBar.FitArtwork(cx);
	AutoArrangeWindows ();
}

struct BROADCASTMESSAGE
{
	UINT message;
	WPARAM wParam;
	LPARAM lParam;
};

BOOL 
CMainFrame::SendBroadcastProc(
HWND hwnd,
LPARAM lParam)
{
	BROADCASTMESSAGE * pMsg = (BROADCASTMESSAGE*)lParam;
	CWnd::FromHandle (hwnd)->SendMessageToDescendants (pMsg->message, pMsg->wParam, pMsg->lParam);
	return TRUE;
}

void 
CMainFrame::SendMessageToAllChildWindows(
UINT nMsg,
WPARAM wParam,
LPARAM lParam)
{
	BROADCASTMESSAGE msg;
	msg.message = nMsg;
	msg.wParam = wParam;
	msg.lParam = lParam;

	EnumThreadWindows (GetCurrentThreadId (), SendBroadcastProc, (LPARAM)&msg);
}

void 
CMainFrame::OnPaletteChanged(
CWnd* pFocusWnd)
{
	// Are we even in palette mode?
	{
		CClientDC dc(this);
		if ((dc.GetDeviceCaps (RASTERCAPS) & RC_PALETTE) == 0)
			return;
	}

	SendMessageToAllChildWindows (WM_PALETTECHANGED, (WPARAM)pFocusWnd->GetSafeHwnd ());
	CMDIFrameWnd::OnPaletteChanged (pFocusWnd);
}

BOOL
CMainFrame::OnQueryNewPalette()
{
	return theApp.QueryNewPaletteCommon (this);
}

void
CMainFrame::OnSysColorChange()
{
	SendMessageToAllChildWindows (WM_SYSCOLORCHANGE);
	CMDIFrameWnd::OnSysColorChange();
}

