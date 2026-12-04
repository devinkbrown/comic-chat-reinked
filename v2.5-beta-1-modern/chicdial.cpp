// chicdial.cpp : implementation file
//
// This is a part of the Microsoft Foundation Classes C++ library.
// Copyright (C) 1992-1995 Microsoft Corporation
// All rights reserved.
//
// This source code is only intended as a supplement to the
// Microsoft Foundation Classes Reference and related
// electronic documentation provided with the library.
// See these sources for detailed information regarding the
// Microsoft Foundation Classes product.

#include "stdafx.h"
#include "chat.h"

#ifdef _DEBUG
#undef THIS_FILE
static char BASED_CODE THIS_FILE[] = __FILE__;
#endif

/////////////////////////////////////////////////////////////////////////////
// CCSDialog dialog

CCSDialog::CCSDialog(UINT nIDTemplate, CWnd* pParentWnd)
	: CDialog(nIDTemplate, pParentWnd)
{
}

CCSDialog::CCSDialog(LPCTSTR lpszTemplateName, CWnd* pParentWnd)
	: CDialog(lpszTemplateName, pParentWnd)
{
}

CCSDialog::CCSDialog() : CDialog()
{
}

INT_PTR CCSDialog::DoModal() {
	::ReleaseCapture();
	return (CDialog::DoModal());
} 


BEGIN_MESSAGE_MAP(CCSDialog, CDialog)
	//{{AFX_MSG_MAP(CCSDialog)
	//}}AFX_MSG_MAP
	ON_MESSAGE(WM_HELP, OnHelp)
	ON_MESSAGE(WM_CONTEXTMENU, OnHelpContextMenu)
	ON_WM_QUERYNEWPALETTE()
END_MESSAGE_MAP()


/////////////////////////////////////////////////////////////////////////////
// CCSDialog message handlers

LRESULT CCSDialog::OnHelp(WPARAM, LPARAM lParam)
{
	::WinHelp( (HWND)((LPHELPINFO)lParam)->hItemHandle, AfxGetApp()->m_pszHelpFilePath,
		HELP_WM_HELP, (DWORD_PTR)GetHelpIDs());
	return 0;
}

LRESULT CCSDialog::OnHelpContextMenu(WPARAM wParam, LPARAM)
{
	::WinHelp((HWND)wParam, AfxGetApp()->m_pszHelpFilePath,
		HELP_CONTEXTMENU, (DWORD_PTR)GetHelpIDs());
	return 0;
}

BOOL CCSDialog::OnInitDialog() 
{
	CDialog::OnInitDialog();
	ModifyStyleEx(0, WS_EX_CONTEXTHELP);		
	return TRUE;  // return TRUE unless you set the focus to a control
	              // EXCEPTION: OCX Property Pages should return FALSE
}

BOOL
CCSDialog::OnQueryNewPalette()
{
	return theApp.QueryNewPaletteCommon (this);
}

/////////////////////////////////////////////////////////////////////////////
// CCSPropertyPage

IMPLEMENT_DYNAMIC(CCSPropertyPage, CPropertyPage)

CCSPropertyPage::CCSPropertyPage(UINT nIDTemplate, UINT nIDCaption)
	: CPropertyPage(nIDTemplate, nIDCaption)
{
	m_nPageScrollPos = 0;
	m_nPageScrollLimit = 0;
	m_psp.dwFlags &= ~PSP_HASHELP;
}

CCSPropertyPage::CCSPropertyPage(LPCTSTR lpszTemplateName, 
	UINT nIDCaption) : CPropertyPage(lpszTemplateName, nIDCaption)
{
	m_nPageScrollPos = 0;
	m_nPageScrollLimit = 0;
	m_psp.dwFlags &= ~PSP_HASHELP;
}

void
CCSPropertyPage::EnableButton(
UINT nID,
BOOL bEnable)
{
	HWND hwnd = ::GetDlgItem (m_hWnd, nID);
	ASSERT (hwnd);
	BOOL bWasEnabled = ::IsWindowEnabled (hwnd);
	if (bEnable == bWasEnabled)
		return;
	BOOL bFocusDisabling = !bEnable && ::GetFocus () == hwnd;
	if (bFocusDisabling)
	{
		// Need to do some weird stuff because of Windows bug affecting the scenario
		// where a button with focus is disabled.
		NextDlgCtrl ();
		HWND hwndFocus = ::GetFocus ();
		SendMessage (WM_NEXTDLGCTL, (WPARAM)::GetDlgItem (GetParent ()->m_hWnd, IDOK), TRUE);
		SendMessage (WM_NEXTDLGCTL, (WPARAM)hwndFocus, TRUE);
	}
	::EnableWindow (hwnd, bEnable);
}

void
CCSPropertyPage::EnableControl(
UINT nID,
BOOL bEnable)
{
	HWND hwnd = ::GetDlgItem (m_hWnd, nID);
	ASSERT (hwnd);
	BOOL bWasEnabled = ::IsWindowEnabled (hwnd);
	if (bEnable == bWasEnabled)
		return;
	::EnableWindow (hwnd, bEnable);
}

void 
CCSPropertyPage::EnableControlRange(
UINT nIDFrom, 
UINT nIDTo, 
BOOL bEnable)
{
	ASSERT_VALID(this);
	HWND hwnd = ::GetDlgItem (m_hWnd, nIDFrom);
	ASSERT(hwnd != NULL);
	while (hwnd != NULL)
	{
		if (bEnable != ::IsWindowEnabled (hwnd))
			::EnableWindow (hwnd, bEnable);
		hwnd = ::GetDlgCtrlID (hwnd) == nIDTo ? NULL : ::GetNextWindow (hwnd, GW_HWNDNEXT);
	} 
}
BEGIN_MESSAGE_MAP(CCSPropertyPage, CPropertyPage)
	//{{AFX_MSG_MAP(CCSPropertyPage)
	//}}AFX_MSG_MAP
	ON_WM_SIZE()
	ON_WM_VSCROLL()
	ON_MESSAGE(WM_HELP, OnHelp)
	ON_MESSAGE(WM_CONTEXTMENU, OnHelpContextMenu)
END_MESSAGE_MAP()


/////////////////////////////////////////////////////////////////////////////
// CCSPropertyPage message handlers

BOOL CCSPropertyPage::OnInitDialog()
{
	BOOL result = CPropertyPage::OnInitDialog();
	m_nPageScrollPos = 0;
	m_nPageScrollLimit = 0;
	UpdatePageScroll();
	return result;
}

void CCSPropertyPage::OnSize(UINT nType, int cx, int cy)
{
	CPropertyPage::OnSize(nType, cx, cy);
	UpdatePageScroll();
}

void CCSPropertyPage::UpdatePageScroll()
{
	if (!GetSafeHwnd())
		return;
	CRect client;
	GetClientRect(&client);
	if (client.IsRectEmpty())
		return;
	// Let the list scroll its own rows, so its selection and scroll buttons
	// stay visible together when the surrounding page is shorter than the list.
	CWnd* choices = GetDlgItem(IDC_AVLIST);
	if (!choices)
		choices = GetDlgItem(IDC_BACKLIST);
	if (choices) {
		CRect list;
		choices->GetWindowRect(&list);
		UINT dpi = ::GetDpiForWindow(m_hWnd);
		if (!m_choiceListHeight && list.Height() > client.Height()) {
			m_choiceListHeight = list.Height();
			m_choiceListDpi = dpi;
		}
		if (m_choiceListHeight) {
			int natural = ::MulDiv(m_choiceListHeight, dpi, m_choiceListDpi);
			int height = min(natural, client.Height());
			if (list.Height() != height)
				choices->SetWindowPos(NULL, 0, 0, list.Width(), height,
					SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
			if (height == natural)
				m_choiceListHeight = 0;
		}
	}
	int contentBottom = client.bottom;
	for (CWnd* child = GetWindow(GW_CHILD); child != NULL;
		 child = child->GetNextWindow(GW_HWNDNEXT))
	{
		if (!(child->GetStyle() & WS_VISIBLE))
			continue;
		CRect rect;
		child->GetWindowRect(&rect);
		ScreenToClient(&rect);
		contentBottom = max(contentBottom, rect.bottom + m_nPageScrollPos);
	}
	int scrollLimit = max(0, contentBottom - client.Height());
	if (scrollLimit > 0 && !(GetStyle() & WS_VSCROLL))
		ModifyStyle(0, WS_VSCROLL, SWP_FRAMECHANGED);
	else if (scrollLimit == 0 && (GetStyle() & WS_VSCROLL))
		ModifyStyle(WS_VSCROLL, 0, SWP_FRAMECHANGED);
	if (scrollLimit == 0 && m_nPageScrollPos != 0)
	{
		ScrollWindowEx(0, m_nPageScrollPos, NULL, NULL, NULL, NULL,
			SW_SCROLLCHILDREN | SW_INVALIDATE);
		m_nPageScrollPos = 0;
	}
	GetClientRect(&client);
	contentBottom = client.bottom;
	for (CWnd* child = GetWindow(GW_CHILD); child != NULL;
		 child = child->GetNextWindow(GW_HWNDNEXT))
	{
		if (!(child->GetStyle() & WS_VISIBLE))
			continue;
		CRect rect;
		child->GetWindowRect(&rect);
		ScreenToClient(&rect);
		contentBottom = max(contentBottom, rect.bottom + m_nPageScrollPos);
	}
	m_nPageScrollLimit = max(0, contentBottom - client.Height());
	ScrollPageTo(m_nPageScrollPos);
	SCROLLINFO info = {};
	info.cbSize = sizeof(info);
	info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
	info.nMin = 0;
	info.nMax = max(0, contentBottom - 1);
	info.nPage = client.Height();
	info.nPos = m_nPageScrollPos;
	SetScrollInfo(SB_VERT, &info, TRUE);
}

void CCSPropertyPage::OnVScroll(UINT nSBCode, UINT nPos, CScrollBar*)
{
	int newPos = m_nPageScrollPos;
	CRect client;
	SCROLLINFO info = {};
	info.cbSize = sizeof(info);
	info.fMask = SIF_TRACKPOS;
	switch (nSBCode)
	{
	case SB_TOP: newPos = 0; break;
	case SB_BOTTOM: newPos = m_nPageScrollLimit; break;
	case SB_LINEUP: newPos -= max(12, ::MulDiv(24, ::GetDpiForWindow(GetSafeHwnd()), 96)); break;
	case SB_LINEDOWN: newPos += max(12, ::MulDiv(24, ::GetDpiForWindow(GetSafeHwnd()), 96)); break;
	case SB_PAGEUP: GetClientRect(&client); newPos -= max(24, client.Height() - 24); break;
	case SB_PAGEDOWN: GetClientRect(&client); newPos += max(24, client.Height() - 24); break;
	case SB_THUMBPOSITION:
	case SB_THUMBTRACK:
		GetScrollInfo(SB_VERT, &info);
		newPos = info.nTrackPos;
		break;
	default: return;
	}
	ScrollPageTo(newPos);
}

void CCSPropertyPage::ScrollPageTo(int newPos)
{
	newPos = min(max(0, newPos), m_nPageScrollLimit);
	if (newPos == m_nPageScrollPos)
		return;
	int delta = m_nPageScrollPos - newPos;
	m_nPageScrollPos = newPos;
	ScrollWindowEx(0, delta, NULL, NULL, NULL, NULL,
		SW_SCROLLCHILDREN | SW_INVALIDATE);
	SetScrollPos(SB_VERT, m_nPageScrollPos, TRUE);
}

void CCSPropertyPage::RevealFocusedControl()
{
	HWND focus = ::GetFocus();
	if (!m_nPageScrollLimit || !::IsChild(m_hWnd, focus))
		return;
	while (::GetParent(focus) != m_hWnd)
		focus = ::GetParent(focus);
	CRect rect, client;
	::GetWindowRect(focus, &rect);
	ScreenToClient(&rect);
	GetClientRect(&client);
	if (rect.top < client.top || rect.Height() > client.Height())
		ScrollPageTo(m_nPageScrollPos + rect.top);
	else if (rect.bottom > client.bottom)
		ScrollPageTo(m_nPageScrollPos + rect.bottom - client.bottom);
}

LRESULT CCSPropertyPage::OnHelp(WPARAM, LPARAM lParam)
{
	::WinHelp( (HWND)((LPHELPINFO)lParam)->hItemHandle, AfxGetApp()->m_pszHelpFilePath,
		HELP_WM_HELP, (DWORD_PTR)GetHelpIDs());
	return 0;
}

LRESULT CCSPropertyPage::OnHelpContextMenu(WPARAM wParam, LPARAM)
{
	::WinHelp((HWND)wParam, AfxGetApp()->m_pszHelpFilePath,
		HELP_CONTEXTMENU, (DWORD_PTR)GetHelpIDs());
	return 0;
}

/////////////////////////////////////////////////////////////////////////////
// CCSPropertySheet

BEGIN_MESSAGE_MAP(CCSPropertySheet, CPropertySheet)
	//{{AFX_MSG_MAP(CCSPropertySheet)
	ON_WM_NCCREATE()
	//}}AFX_MSG_MAP
	ON_MESSAGE(WM_HELP, OnHelp)
	ON_MESSAGE(WM_CONTEXTMENU, OnHelpContextMenu)
	ON_WM_QUERYNEWPALETTE()
END_MESSAGE_MAP()

CCSPropertySheet::CCSPropertySheet(UINT nIDCaption, CWnd *pParentWnd, 
	UINT iSelectPage) : CPropertySheet(nIDCaption, pParentWnd, iSelectPage)
{
}

CCSPropertySheet::CCSPropertySheet(LPCTSTR pszCaption, CWnd *pParentWnd, 
	UINT iSelectPage) : CPropertySheet(pszCaption, pParentWnd, iSelectPage)
{
}

BOOL CCSPropertySheet::OnInitDialog()
{
	BOOL result = CPropertySheet::OnInitDialog();
	FitToWorkArea();
	return result;
}

BOOL CCSPropertySheet::PreTranslateMessage(MSG* message)
{
	const bool keyboard = message->message >= WM_KEYFIRST && message->message <= WM_KEYLAST;
	BOOL handled = CPropertySheet::PreTranslateMessage(message);
	if (keyboard && GetSafeHwnd()) {
		CCSPropertyPage* page = DYNAMIC_DOWNCAST(CCSPropertyPage, GetActivePage());
		if (page)
			page->RevealFocusedControl();
	}
	return handled;
}

void CCSPropertySheet::FitToWorkArea()
{
	HMONITOR monitor = ::MonitorFromWindow(GetSafeHwnd(), MONITOR_DEFAULTTONEAREST);
	MONITORINFO monitorInfo = {};
	monitorInfo.cbSize = sizeof(monitorInfo);
	if (!monitor || !::GetMonitorInfo(monitor, &monitorInfo))
		return;
	FitToWorkArea(CRect(monitorInfo.rcWork), ::GetDpiForWindow(GetSafeHwnd()));
}

void CCSPropertySheet::FitToWorkArea(const CRect& workArea, UINT dpi)
{
	CRect windowRect, oldClient;
	GetWindowRect(&windowRect);
	GetClientRect(&oldClient);
	const int margin = max(8, ::MulDiv(8, dpi, 96));
	int maxWidth = max(1, workArea.Width() - margin * 2);
	int maxHeight = max(1, workArea.Height() - margin * 2);
	int width = min(windowRect.Width(), maxWidth);
	int height = min(windowRect.Height(), maxHeight);
	if (height < windowRect.Height())
		width = min(maxWidth, width + ::GetSystemMetricsForDpi(SM_CXVSCROLL, dpi));
	if (width == windowRect.Width() && height == windowRect.Height())
		return;
	int left = workArea.left + (workArea.Width() - width) / 2;
	int top = workArea.top + (workArea.Height() - height) / 2;
	SetWindowPos(NULL, left, top, width, height,
		SWP_NOZORDER | SWP_NOACTIVATE);
	CRect newClient;
	GetClientRect(&newClient);
	LayoutAfterFit(oldClient, newClient.Width() - oldClient.Width(),
		newClient.Height() - oldClient.Height(), dpi);
}

void CCSPropertySheet::LayoutAfterFit(const CRect& oldClient,
	int deltaWidth, int deltaHeight, UINT dpi)
{
	CTabCtrl* tab = GetTabControl();
	if (tab)
	{
		CRect tabRect;
		tab->GetWindowRect(&tabRect);
		ScreenToClient(&tabRect);
		tabRect.right += deltaWidth;
		tabRect.bottom += deltaHeight;
		tab->SetWindowPos(NULL, tabRect.left, tabRect.top,
			tabRect.Width(), tabRect.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
		CRect pageRect;
		tab->GetWindowRect(&pageRect);
		ScreenToClient(&pageRect);
		tab->AdjustRect(FALSE, &pageRect);
		CPropertyPage* page = GetActivePage();
		if (page && page->GetSafeHwnd())
			page->SetWindowPos(NULL, pageRect.left, pageRect.top,
				pageRect.Width(), pageRect.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
	}

	const UINT buttonIds[] = { IDOK, IDCANCEL, ID_APPLY_NOW, IDHELP };
	struct ButtonPlacement { CWnd* window; int width; int y; int height; };
	ButtonPlacement buttons[_countof(buttonIds)];
	int buttonCount = 0;
	int bottomMargin = 0;
	for (int i = 0; i < _countof(buttonIds); ++i)
	{
		CWnd* button = GetDlgItem(buttonIds[i]);
		if (!button || !(button->GetStyle() & WS_VISIBLE))
			continue;
		CRect rect;
		button->GetWindowRect(&rect);
		ScreenToClient(&rect);
		buttons[buttonCount++] = { button, rect.Width(), rect.top, rect.Height() };
		bottomMargin = max(bottomMargin, oldClient.bottom - rect.bottom);
	}
	if (buttonCount > 0)
	{
		CRect client;
		GetClientRect(&client);
		int right = client.right - max(4, ::MulDiv(8, dpi, 96));
		int gap = max(3, ::MulDiv(6, dpi, 96));
		int y = client.bottom - bottomMargin - buttons[0].height;
		for (int i = buttonCount - 1; i >= 0; --i)
		{
			right -= buttons[i].width;
			buttons[i].window->SetWindowPos(NULL, right, y,
				buttons[i].width, buttons[i].height, SWP_NOZORDER | SWP_NOACTIVATE);
			right -= gap;
		}
	}
}

int 
CCSPropertySheet::GetPageIndexFromID(
UINT nID)
{
	for (int i = m_pages.GetUpperBound (); i >= 0; i--)
	{
		CPropertyPage* pPage = GetPage (i);
		if (pPage->m_psp.pszTemplate == MAKEINTRESOURCE(nID))
			return i;
	}
	return -1;
}

/////////////////////////////////////////////////////////////////////////////
// CCSPropertySheet message handlers

LRESULT CCSPropertySheet::OnHelp(WPARAM wParam, LPARAM lParam)
{
	GetActivePage()->SendMessage(WM_HELP, wParam, lParam);
	return 0;
}

LRESULT CCSPropertySheet::OnHelpContextMenu(WPARAM wParam, LPARAM lParam)
{
	GetActivePage()->SendMessage(WM_CONTEXTMENU, wParam, lParam);
	return 0;
}

#if 0
BOOL CCSPropertySheet::PreCreateWindow(CREATESTRUCT& cs)
{
	cs.dwExStyle |= WS_EX_CONTEXTHELP;
	return CPropertySheet::PreCreateWindow(cs);
}
#endif

BOOL CCSPropertySheet::OnNcCreate(LPCREATESTRUCT lpCreateStruct) 
{
	lpCreateStruct->dwExStyle |= WS_EX_CONTEXTHELP;
	if (!CPropertySheet::OnNcCreate(lpCreateStruct))
		return FALSE;
	
	lpCreateStruct->dwExStyle |= WS_EX_CONTEXTHELP;
	ModifyStyleEx(0, WS_EX_CONTEXTHELP);
	
	return TRUE;
}

BOOL
CCSPropertySheet::OnQueryNewPalette()
{
	return theApp.QueryNewPaletteCommon (this);
}


