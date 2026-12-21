// MainFrm.cpp : implementation of the CMainFrame class
//

#include "stdafx.h"
#include <algorithm>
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
#include "uitheme.h"
#include <afxpriv.h>
#include <afxstat_.h>
#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp) ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp) ((int)(short)HIWORD(lp))
#endif
#include <uxtheme.h>
#include <shellapi.h>
#pragma comment(lib, "uxtheme.lib")
#include "memblst.h"
#include "protsupp.h"
#include "mfcscript.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

extern CChatApp theApp;

/////////////////////////////////////////////////////////////////////////////
// CMainFrame

IMPLEMENT_DYNAMIC(CMainFrame, CMDIFrameWnd)

// View > Script Commands fills itself from the scripts as it opens.
void CMainFrame::OnInitMenuPopup(CMenu* pPopupMenu, UINT nIndex, BOOL bSysMenu)
{
	if (!bSysMenu) ScriptsInitMenuPopup(pPopupMenu);
	if (!bSysMenu) FillWindowMenu(pPopupMenu);
	CMDIFrameWnd::OnInitMenuPopup(pPopupMenu, nIndex, bSysMenu);
}

namespace {

const UINT kTrayId = 1;

UINT TaskbarCreatedMessage()
{
	static const UINT message = RegisterWindowMessageA("TaskbarCreated");
	return message;
}

// Kept in the registry beside the theme: the client's profile file lives in
// the Windows folder, which programs cannot write to.
const char kWindowKey[] = "Software\\Microsoft\\Microsoft Comic Chat\\Window";

DWORD WindowSetting(const char* name, DWORD fallback)
{
	DWORD value = 0, size = sizeof(value);
	if (RegGetValueA(HKEY_CURRENT_USER, kWindowKey, name, RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS)
		return fallback;
	return value;
}

void SetWindowSetting(const char* name, DWORD value)
{
	RegSetKeyValueA(HKEY_CURRENT_USER, kWindowKey, name, REG_DWORD, &value, sizeof(value));
}

bool TrayWanted()
{
	return !theApp.m_bEmbedded && WindowSetting("NotificationIcon", 1) != 0;
}

bool HideWhenMinimized()
{
	return WindowSetting("MinimizeToNotificationArea", 0) != 0;
}

// The app's icon at the notification area's size, plain or with a dot.
HICON TrayIcon(bool badge)
{
	static HICON plain = NULL, badged = NULL;
	static int madeSize = 0;
	static COLORREF madeColor = CLR_INVALID;
	const int size = GetSystemMetrics(SM_CXSMICON);
	if (size != madeSize)
	{
		if (plain) DestroyIcon(plain);
		if (badged) DestroyIcon(badged);
		plain = badged = NULL;
		madeSize = size;
	}
	if (!plain)
		plain = (HICON) LoadImage(AfxGetResourceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME), IMAGE_ICON, size, size, 0);
	if (!badge)
		return plain;
	if (badged && madeColor != ui::Highlight())
	{
		DestroyIcon(badged);
		badged = NULL;
	}
	if (!badged)
	{
		badged = ui::BadgedIcon(plain, size);
		madeColor = ui::Highlight();
	}
	return badged ? badged : plain;
}

template <size_t N>
void SetWide(wchar_t (&to)[N], const CString& from)
{
	const CString cut = from.Left(int(N) - 1);	// never more wide characters than bytes
	const int n = MultiByteToWideChar(CP_ACP, 0, cut, cut.GetLength(), to, int(N) - 1);
	to[n > 0 ? n : 0] = 0;
}

} // namespace

BEGIN_MESSAGE_MAP(CMainFrame, CMDIFrameWnd)
	//{{AFX_MSG_MAP(CMainFrame)
	ON_WM_CREATE()
	ON_WM_INITMENUPOPUP()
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
	ON_COMMAND(ID_WINDOW_NEXTTAB, OnWindowNextTab)
	ON_COMMAND(ID_WINDOW_PREVTAB, OnWindowPrevTab)
	ON_COMMAND(ID_WINDOW_TEAROFF, OnWindowTearOff)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_TEAROFF, OnUpdateWindowTearOff)
	ON_COMMAND(ID_WINDOW_REATTACHALL, OnWindowReattachAll)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_REATTACHALL, OnUpdateWindowReattachAll)
	ON_COMMAND_RANGE(ID_WINDOW_ROOM_FIRST, ID_WINDOW_ROOM_LAST, OnWindowRoom)
	ON_UPDATE_COMMAND_UI(ID_WINDOW_TILE_AUTO, OnUpdateWindowTileAuto)
	ON_WM_SIZE()
	ON_COMMAND(ID_VIEW_TRAYICON, OnViewTrayIcon)
	ON_UPDATE_COMMAND_UI(ID_VIEW_TRAYICON, OnUpdateViewTrayIcon)
	ON_COMMAND(ID_VIEW_MINTOTRAY, OnViewMinToTray)
	ON_COMMAND(ID_TRAY_OPEN, ShowFromTray)
	ON_UPDATE_COMMAND_UI(ID_VIEW_MINTOTRAY, OnUpdateViewMinToTray)
	ON_WM_QUERYNEWPALETTE()
	ON_WM_PALETTECHANGED()
	ON_WM_SYSCOLORCHANGE()
	ON_WM_MENUSELECT()
	//}}AFX_MSG_MAP
	ON_WM_CLOSE()
	ON_MESSAGE(WM_HIDE_CHILD_MENU, OnHideChildMenu)
//	ON_MESSAGE(WM_SETMESSAGESTRING, OnSetMessageString)
END_MESSAGE_MAP()

// The menus live in the title bar. Whenever MFC or the MDI client gives the
// frame a menu (a room opening or becoming active), the bar takes it and the
// frame keeps none, so Windows draws no menu bar. A maximized room window
// would add its own icon and buttons to that menu; the bar leaves them out.
void CMainFrame::AdoptMenu()
{
	if (!m_bCustomFrame || !m_titleBar.GetSafeHwnd())
		return;
	HMENU hMenu = ::GetMenu(m_hWnd);
	if (hMenu)
	{
		m_titleBar.SetBarMenu(hMenu);
		::SetMenu(m_hWnd, NULL);
	}
	else
		m_titleBar.SetBarMenu(m_titleBar.BarMenu());
}

HMENU CMainFrame::MainMenu()
{
	HMENU hMenu = ::GetMenu(m_hWnd);
	if (!hMenu && m_titleBar.GetSafeHwnd())
		hMenu = m_titleBar.BarMenu();
	return hMenu;
}

void CMainFrame::OnUpdateFrameMenu(HMENU hMenuAlt)
{
	CMDIFrameWnd::OnUpdateFrameMenu(hMenuAlt);
	AdoptMenu();
}

LRESULT CMainFrame::OnHideChildMenu(WPARAM, LPARAM)
{
	AdoptMenu();
	return 0;
}

LRESULT CMdiMenuWatch::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	// Behind the tabs: the theme's window colour, not the old grey workspace.
	if (message == WM_ERASEBKGND)
	{
		CRect rect;
		GetClientRect(&rect);
		::SetBkColor((HDC) wParam, ui::Window());
		::ExtTextOut((HDC) wParam, 0, 0, ETO_OPAQUE, &rect, NULL, 0, NULL);
		return 1;
	}
	const LRESULT result = CWnd::WindowProc(message, wParam, lParam);
	if ((message == WM_MDISETMENU || message == WM_MDIREFRESHMENU) && m_pFrame)
		m_pFrame->AdoptMenu();
	return result;
}

// For code that changes the menus (the Member and View menus, macros).
CMenu* FrameMenu()
{
	CMainFrame* pFrame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
	if (!pFrame)
		return AfxGetMainWnd() ? AfxGetMainWnd()->GetMenu() : NULL;
	HMENU hMenu = pFrame->MainMenu();
	return hMenu ? CMenu::FromHandle(hMenu) : NULL;
}

void RedrawFrameMenu()
{
	CMainFrame* pFrame = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
	if (pFrame && pFrame->m_bCustomFrame)
		pFrame->m_titleBar.Refresh();
	else if (AfxGetMainWnd())
		AfxGetMainWnd()->DrawMenuBar();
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

	if (!m_wndToolBar.Create(this))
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
	if (!(theApp.m_flags1 & F1_SHOWTABBAR)) m_wndTabBar.ShowWindow(SW_HIDE);

	// Our own title bar, with the menus in it.
	if (!theApp.m_bEmbedded && m_titleBar.Create(this, AFX_IDW_CONTROLBAR_FIRST + 40))
	{
		m_titleBar.SetWindowPos(&wndTop, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		m_mdiWatch.m_pFrame = this;
		m_mdiWatch.SubclassWindow(m_hWndMDIClient);
		m_bCustomFrame = true;
		SetWindowPos(NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		PostMessage(WM_HIDE_CHILD_MENU);	// after LoadFrame has noted the default menu
	}

	ScriptsStart(this);
	UpdateTrayIcon();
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
	else {
		// First run: the same window as the Qt, Mac and GTK clients, 1180 x 790
		// at 100% scaling, centred in the work area and never larger than it.
		CRect work;
		if (!::SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0)) work.SetRect(0, 0, 1280, 800);
		HDC screen = ::GetDC(NULL);
		const int dpi = screen ? ::GetDeviceCaps(screen, LOGPIXELSX) : 96;
		if (screen) ::ReleaseDC(NULL, screen);
		cs.cx = (std::min)(MulDiv(1180, dpi, 96), work.Width());
		cs.cy = (std::min)(MulDiv(790, dpi, 96), work.Height());
		cs.x = work.left + (work.Width() - cs.cx) / 2;
		cs.y = work.top + (work.Height() - cs.cy) / 2;
	}

	return CMDIFrameWnd::PreCreateWindow(cs);
}

// Save user settings (fonts, colors, panel layout, ...) at frame close, BEFORE
// the window teardown. On a modern DEBUG build that teardown can trip framework
// assertions that prevent CChatApp::ExitInstance (the original save point) from
// running; saving here guarantees the settings persist either way. Harmless and
// idempotent in Release, where ExitInstance also runs normally.
// The title names the network and the room of the active window, so with
// several servers open it says which one you are looking at.
void CMainFrame::OnUpdateFrameTitle(BOOL bAddToTitle)
{
	if ((GetStyle() & FWS_ADDTOTITLE) == 0)
		return;
	CMDIChildWnd* child = MDIGetActive();
	CString title = FrameTitleFor(child ? child->GetActiveDocument() : NULL);
	CString now;
	GetWindowText(now);
	if (now != title)
	{
		SetWindowText(title);
		if (m_trayShown)
			UpdateTrayIcon();		// its tip names the room too
	}
	if (m_titleBar.GetSafeHwnd())
		m_titleBar.Refresh();
}

void CMainFrame::OnClose()
{
	// Settings are saved from the first connection (its nickname and so on).
	SetCurrentConnection(ConnectionAt(0));
	theApp.SaveToReg(FALSE /*bShort*/);
	KillTimer(ID_SCRIPT_TICK);
	ScriptsStop();
	CMDIFrameWnd::OnClose();
}





void CMainFrame::RefreshStatusBar()
{
    if (!m_wndStatusBar.GetSafeHwnd()) return;
    LOGFONT font = {};
    font.lfHeight = -DpiScale(13);
    font.lfWeight = FW_NORMAL;
    font.lfCharSet = DEFAULT_CHARSET;
    lstrcpyn(font.lfFaceName, ui::UiFaceName(), LF_FACESIZE);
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

    if (message == WM_ACTIVATEAPP && wParam) {
        ui::ClearAttention(m_hWnd);
        if (m_trayBadge) {
            m_trayBadge = false;
            m_trayWhy.Empty();
            UpdateTrayIcon();
        }
    }
    if (message == WM_TRAY_NOTIFY) {
        // NOTIFYICON_VERSION_4: the event is in the low word of lParam, and
        // where it happened in wParam.
        switch (LOWORD(lParam)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
        case NIN_BALLOONUSERCLICK:
            ShowFromTray();
            break;
        case WM_CONTEXTMENU:
            ShowTrayMenu(CPoint(short(LOWORD(wParam)), short(HIWORD(wParam))));
            break;
        }
        return 0;
    }
    if (message == TaskbarCreatedMessage() && message) {
        // Explorer started again: the icon has to be added again.
        m_trayShown = false;
        UpdateTrayIcon();
        return 0;
    }
    if (message == WM_DESTROY && m_trayShown) {
        NOTIFYICONDATAW data = { sizeof(data) };
        data.hWnd = m_hWnd;
        data.uID = kTrayId;
        Shell_NotifyIconW(NIM_DELETE, &data);
        m_trayShown = false;
    }
    // Back from a room in a window of its own: this window's room is current.
    if (message == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE)
        NoteMainWindowActive();
    if (message == WM_ACTIVATEAPP && ::IsWindow(m_titleBar.GetSafeHwnd()))
        m_titleBar.SetActive(wParam != FALSE);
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
    // Windows switched between light and dark apps, or changed its accent.
    if ((message == WM_SETTINGCHANGE && lParam && !lstrcmpi(reinterpret_cast<LPCTSTR>(lParam), _T("ImmersiveColorSet"))) ||
        message == WM_DWMCOLORIZATIONCOLORCHANGED)
        ui::SystemThemeChanged();
    if (message == WM_SYSCOLORCHANGE || message == WM_SETTINGCHANGE)
        RefreshStatusBar();

    if (m_bCustomFrame) {
        bool handled = false;
        const LRESULT result = CustomFrameMessage(message, wParam, lParam, handled);
        if (handled)
            return result;
    }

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

	if (m_bCustomFrame)
	{
		switch (pMsg->message)
		{
		case WM_SYSKEYDOWN:
			if (pMsg->wParam == VK_MENU)
			{
				if (!(pMsg->lParam & 0x40000000))	// not a repeat
					m_bAltAlone = true;
			}
			else
				m_bAltAlone = false;
			break;
		case WM_KEYDOWN:
		case WM_LBUTTONDOWN:
		case WM_RBUTTONDOWN:
		case WM_MBUTTONDOWN:
		case WM_NCLBUTTONDOWN:
			m_bAltAlone = false;
			break;
		}
	}

	// pass message on to MFC
	if (CMDIFrameWnd::PreTranslateMessage(pMsg))
		return TRUE;

	if (m_bCustomFrame && m_titleBar.GetSafeHwnd())
	{
		switch (pMsg->message)
		{
		case WM_SYSKEYUP:
			// Alt on its own, as on a menu bar.
			if (pMsg->wParam == VK_MENU && m_bAltAlone)
			{
				m_bAltAlone = false;
				m_titleBar.KeyMenu(0);
				return TRUE;
			}
			break;
		case WM_SYSKEYDOWN:
			if (pMsg->wParam == VK_F10 && GetKeyState(VK_SHIFT) >= 0)
			{
				m_titleBar.KeyMenu(0);
				return TRUE;
			}
			break;
		case WM_SYSCHAR:
			// Alt and a menu's letter; Alt+Space and Alt+- are the window menus.
			m_bAltAlone = false;
			if (pMsg->wParam != ' ' && pMsg->wParam != '-' && m_titleBar.KeyMenu((UINT) pMsg->wParam))
				return TRUE;
			break;
		}
	}
	return FALSE;
}

// The window without its caption and menu bar: the title bar is the top of
// the client area, and the frame keeps its other edges.
LRESULT CMainFrame::CustomFrameMessage(UINT message, WPARAM wParam, LPARAM lParam, bool& handled)
{
	auto isButton = [](WPARAM hit) { return hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE; };
	switch (message)
	{
	case WM_NCCALCSIZE:
	{
		RECT* rect = wParam ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0] : reinterpret_cast<RECT*>(lParam);
		const RECT before = *rect;
		const LRESULT result = CMDIFrameWnd::WindowProc(message, wParam, lParam);
		// Keep the side and bottom edges; a maximized window hangs over the screen by its edge.
		rect->top = before.top + (IsZoomed() ? rect->left - before.left : 0);
		handled = true;
		return result;
	}
	case WM_NCHITTEST:
	{
		LRESULT hit = CMDIFrameWnd::WindowProc(message, wParam, lParam);
		if (hit == HTCLIENT)
		{
			const CPoint point(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
			CRect window;
			GetWindowRect(&window);
			const int edge = CTitleBar::ResizeBorder();
			if (!IsZoomed() && point.y < window.top + edge)
				hit = point.x < window.left + 2 * edge ? HTTOPLEFT : point.x >= window.right - 2 * edge ? HTTOPRIGHT : HTTOP;
			else
			{
				const int bar = m_titleBar.FrameHit(point);
				if (bar != HTNOWHERE && bar != HTCLIENT)
					hit = bar;
			}
		}
		handled = true;
		return hit;
	}
	case WM_NCMOUSEMOVE:
		m_titleBar.SetHotButton(isButton(wParam) ? (int) wParam : 0);
		if (!m_bNcTracking)
		{
			TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE | TME_NONCLIENT, m_hWnd, 0 };
			m_bNcTracking = ::TrackMouseEvent(&track) != FALSE;
		}
		break;
	case WM_NCMOUSELEAVE:
		m_bNcTracking = false;
		m_titleBar.SetHotButton(0);
		m_titleBar.SetPressedButton(0);
		break;
	case WM_NCLBUTTONDOWN:
	case WM_NCLBUTTONDBLCLK:
		if (isButton(wParam))
		{
			// Drawn and handled here: the default would draw the old buttons.
			m_titleBar.SetPressedButton((int) wParam);
			handled = true;
			return 0;
		}
		break;
	case WM_NCLBUTTONUP:
		if (isButton(wParam))
		{
			const bool clicked = m_titleBar.PressedButton() == (int) wParam;
			m_titleBar.SetPressedButton(0);
			if (clicked)
				PostMessage(WM_SYSCOMMAND, wParam == HTMINBUTTON ? SC_MINIMIZE : wParam == HTCLOSE ? SC_CLOSE
				                           : IsZoomed() ? SC_RESTORE : SC_MAXIMIZE, 0);
			handled = true;
			return 0;
		}
		break;
	case WM_NCACTIVATE:
	{
		// Repaint the bar, not a caption that is no longer there. The bar
		// looks active whenever this window, or a window it owns, is the
		// one in front (as MFC keeps the frame active for its own pop-ups).
		{
			HWND front = ::GetForegroundWindow();
			const bool ours = front && (front == m_hWnd || ::GetAncestor(front, GA_ROOTOWNER) == m_hWnd);
			m_titleBar.SetActive(wParam != FALSE || (m_nFlags & WF_STAYACTIVE) != 0 || ours);
		}
		AfxGetThreadState()->m_lastSentMsg.lParam = -1;
		const LRESULT result = CMDIFrameWnd::WindowProc(message, wParam, -1);
		handled = true;
		return result;
	}
	case WM_SETTEXT:
	case WM_SETICON:
	{
		// Windows paints the caption when these change; there is none to paint.
		const DWORD style = GetStyle();
		if (style & WS_VISIBLE)
			::SetWindowLong(m_hWnd, GWL_STYLE, style & ~WS_VISIBLE);
		// The MDI frame would add " - [room]" for a maximized window; the
		// title already names the room.
		const LRESULT result = message == WM_SETTEXT
			? ::DefWindowProc(m_hWnd, message, wParam, lParam)
			: CMDIFrameWnd::WindowProc(message, wParam, lParam);
		if (style & WS_VISIBLE)
			::SetWindowLong(m_hWnd, GWL_STYLE, style);
		m_titleBar.Refresh();
		handled = true;
		return result;
	}
	case WM_SIZE:
		m_titleBar.Refresh();		// maximize and restore swap a glyph
		break;
	case WM_SYSCOMMAND:
		if ((wParam & 0xFFF0) == SC_KEYMENU && lParam != ' ' && lParam != '-')
		{
			if (!m_titleBar.KeyMenu((UINT) lParam))
				::MessageBeep(0);
			handled = true;
			return 0;
		}
		break;
	}
	return 0;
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
	if (m_bCustomFrame)
		m_titleBar.NoteMenuSelect(nFlags, hSysMenu);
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
    const bool onyx = serverConn.IsOnyx();
    if (CCoolToolBarEx* userBar = m_wndToolBar.GetToolBarFromID(IDR_USERTOOLBAR))
        if (userBar->GetSafeHwnd())
            userBar->GetToolBarCtrl().HideButton(ID_ONYX_ROOM_CALL, !onyx);
    ui->Enable(onyx && currentRoom && serverConn.CanCall(currentRoom->m_strChannel));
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
    case ID_SERVICES_TIMEOUT:
        serverConn.ServicesTimeout();
        break;
    case ID_FLOOD_PACE:
        serverConn.SendPacedLines();
        break;
    case ID_SCRIPT_TICK:
        ScriptsTick();
        break;
    case ID_SECOND_FACTOR:
        ConnectionTimerWindow()->KillTimer(ID_SECOND_FACTOR);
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

// Rooms are tabs now, so nothing is tiled; Auto Tile from older versions is
// left alone in the settings but no longer acts.
void
CMainFrame::AutoArrangeWindows()
{
}

void CMainFrame::OnWindowNextTab()		{ NextTab(1); }
void CMainFrame::OnWindowPrevTab()		{ NextTab(-1); }
void CMainFrame::OnWindowTearOff()		{ TearOffCurrent(); }
void CMainFrame::OnWindowReattachAll()	{ ReattachAll(); }
void CMainFrame::OnWindowRoom(UINT nID)	{ ChooseWindowMenuRoom(nID); }

void CMainFrame::OnUpdateWindowTearOff(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(CanTearOffCurrent());
}

void CMainFrame::OnUpdateWindowReattachAll(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(AnyTornOff());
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
	// Minimized into the notification area: no taskbar button.
	if (type == SIZE_MINIMIZED && m_trayShown && HideWhenMinimized())
		ShowWindow(SW_HIDE);
}

/////////////////////////////////////////////////////////////////////////////
// The notification area icon

void CMainFrame::UpdateTrayIcon()
{
	NOTIFYICONDATAW data = { sizeof(data) };
	data.hWnd = m_hWnd;
	data.uID = kTrayId;
	if (!TrayWanted())
	{
		if (m_trayShown)
			Shell_NotifyIconW(NIM_DELETE, &data);
		m_trayShown = false;
		if (!IsWindowVisible())
			ShowFromTray();		// nothing else could bring it back
		return;
	}
	data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
	data.uCallbackMessage = WM_TRAY_NOTIFY;
	data.hIcon = TrayIcon(m_trayBadge);
	CString tip;
	GetWindowText(tip);
	if (tip.IsEmpty())
		tip = "Comic Chat";
	if (m_trayBadge && !m_trayWhy.IsEmpty())
		tip += "\n" + m_trayWhy;
	SetWide(data.szTip, tip);
	if (m_trayShown && Shell_NotifyIconW(NIM_MODIFY, &data))
		return;
	if (Shell_NotifyIconW(NIM_ADD, &data))
	{
		data.uVersion = NOTIFYICON_VERSION_4;
		Shell_NotifyIconW(NIM_SETVERSION, &data);
		m_trayShown = true;
	}
}

void CMainFrame::TrayAttention(const char* why)
{
	if (!m_trayShown)
		return;
	DWORD process = 0;
	GetWindowThreadProcessId(::GetForegroundWindow(), &process);
	if (process == GetCurrentProcessId())
		return;		// you are here already
	m_trayBadge = true;
	m_trayWhy = why ? why : "";
	UpdateTrayIcon();
	// Hidden in the notification area there is no taskbar button to light
	// up, so Windows says it instead.
	if (!IsWindowVisible())
	{
		NOTIFYICONDATAW data = { sizeof(data) };
		data.hWnd = m_hWnd;
		data.uID = kTrayId;
		data.uFlags = NIF_INFO;
		data.dwInfoFlags = NIIF_NONE | NIIF_RESPECT_QUIET_TIME;
		CString title;
		GetWindowText(title);
		SetWide(data.szInfoTitle, title.IsEmpty() ? CString("Comic Chat") : title);
		SetWide(data.szInfo, m_trayWhy);
		Shell_NotifyIconW(NIM_MODIFY, &data);
	}
}

void CMainFrame::ShowFromTray()
{
	if (!IsWindowVisible() || IsIconic())
		ShowWindow(IsIconic() ? SW_RESTORE : SW_SHOW);
	SetForegroundWindow();
}

void CMainFrame::ShowTrayMenu(CPoint ptScreen)
{
	// The program's own commands, so the frame ticks and greys them as it
	// does in its menus.
	CMenu menu;
	menu.CreatePopupMenu();
	menu.AppendMenu(MF_STRING, ID_TRAY_OPEN, "&Open Comic Chat");
	menu.SetDefaultItem(ID_TRAY_OPEN);
	AppendRoomItems(&menu, TRUE);
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, ID_AWAY_TOGGLE, "&Away from Keyboard...");
	menu.AppendMenu(MF_STRING, ID_TURN_OFF_SOUNDS, "Turn Off &Sounds");
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, ID_SESSION_CONNECT, "&New Connection...");
	menu.AppendMenu(MF_STRING, ID_SESSION_DISCONNECT, "&Disconnect");
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, ID_VIEW_MINTOTRAY, "&Minimize to Notification Area");
	menu.AppendMenu(MF_SEPARATOR);
	menu.AppendMenu(MF_STRING, ID_APP_EXIT, "E&xit");
	// The menu closes when you click elsewhere only if this window is in front.
	SetForegroundWindow();
	const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
	const UINT choice = menu.TrackPopupMenu(TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | align,
		ptScreen.x, ptScreen.y, this);
	PostMessage(WM_NULL);
	if (!choice)
		return;
	// Anything but the settings and Exit is done in the window: show it.
	if (choice != ID_VIEW_MINTOTRAY && choice != ID_APP_EXIT && choice != ID_TURN_OFF_SOUNDS)
		ShowFromTray();
	if (choice != ID_TRAY_OPEN)
		PostMessage(WM_COMMAND, choice);
}

void CMainFrame::OnViewTrayIcon()
{
	SetWindowSetting("NotificationIcon", TrayWanted() ? 0 : 1);
	UpdateTrayIcon();
}

void CMainFrame::OnUpdateViewTrayIcon(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(!theApp.m_bEmbedded);
	pCmdUI->SetCheck(TrayWanted());
}

void CMainFrame::OnViewMinToTray()
{
	SetWindowSetting("MinimizeToNotificationArea", HideWhenMinimized() ? 0 : 1);
}

void CMainFrame::OnUpdateViewMinToTray(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(TrayWanted());
	pCmdUI->SetCheck(HideWhenMinimized());
}

void NotifyAttention(const char* why)
{
	CMainFrame* main = DYNAMIC_DOWNCAST(CMainFrame, AfxGetMainWnd());
	if (!main)
		return;
	ui::RequestAttention(main->m_hWnd, why);
	main->TrayAttention(why);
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

