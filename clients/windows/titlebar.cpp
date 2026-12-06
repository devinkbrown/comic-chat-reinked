// titlebar.cpp: the main window's own title bar, with the menus in it.

#include "stdafx.h"
#include "resource.h"
#include "uitheme.h"
#include "dpiscale.h"
#include "titlebar.h"
#include <dwmapi.h>
#include <uxtheme.h>
#include <vector>

CTitleBar* CTitleBar::s_pTracking = NULL;

namespace {

const int kButtons[3] = { HTMINBUTTON, HTMAXBUTTON, HTCLOSE };

int CALLBACK FoundFont(const LOGFONTA*, const TEXTMETRICA*, DWORD, LPARAM found)
{
	*reinterpret_cast<bool*>(found) = true;
	return 0;
}

bool HaveFont(const char* face)
{
	LOGFONTA lf = {};
	lf.lfCharSet = DEFAULT_CHARSET;
	lstrcpynA(lf.lfFaceName, face, LF_FACESIZE);
	bool found = false;
	HDC dc = ::GetDC(NULL);
	::EnumFontFamiliesExA(dc, &lf, FoundFont, reinterpret_cast<LPARAM>(&found), 0);
	::ReleaseDC(NULL, dc);
	return found;
}

UINT UpperKey(UINT ch)
{
	char text[2] = { static_cast<char>(ch & 0xFF), 0 };
	::CharUpperBuffA(text, 1);
	return static_cast<unsigned char>(text[0]);
}

void Fill(CDC& dc, const CRect& rect, COLORREF color)
{
	dc.FillSolidRect(&rect, color);
}

void FillRound(CDC& dc, const CRect& rect, COLORREF color, int radius)
{
	CBrush brush(color);
	CBrush* oldBrush = dc.SelectObject(&brush);
	CGdiObject* oldPen = dc.SelectStockObject(NULL_PEN);
	dc.RoundRect(rect.left, rect.top, rect.right + 1, rect.bottom + 1, radius, radius);
	dc.SelectObject(oldPen);
	dc.SelectObject(oldBrush);
}

} // namespace

int CTitleBar::ResizeBorder()
{
	const UINT dpi = static_cast<UINT>(g_screenDpi);
	return ::GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

CTitleBar::CTitleBar()
	: m_hMenu(NULL), m_hotItem(-1), m_openItem(-1), m_keyItem(-1), m_hotButton(0), m_pressed(0),
	  m_bActive(true), m_bCues(false), m_bTrackingLeave(false), m_hwndRestoreFocus(NULL),
	  m_hOpenPopup(NULL), m_nextItem(-1), m_bNextByKeyboard(false), m_bSelIsPopup(false),
	  m_bInSubmenu(false), m_lastHookPoint(-1, -1), m_hHook(NULL),
	  m_font(NULL), m_glyphFont(NULL), m_icon(NULL), m_fontDpi(0),
	  m_bFontMica(false), m_bMica(false), m_extended(0)
{
}

CTitleBar::~CTitleBar()
{
	if (m_font) ::DeleteObject(m_font);
	if (m_glyphFont) ::DeleteObject(m_glyphFont);
	if (m_icon) ::DestroyIcon(m_icon);
}

BOOL CTitleBar::Create(CFrameWnd* pFrame, UINT nID)
{
	m_dwStyle = CBRS_ALIGN_TOP;		// no borders, no docking
	CString cls = AfxRegisterWndClass(CS_DBLCLKS, ::LoadCursor(NULL, IDC_ARROW));
	return CWnd::Create(cls, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, CRect(0, 0, 0, 0), pFrame, nID);
}

CSize CTitleBar::CalcFixedLayout(BOOL, BOOL)
{
	return CSize(32767, DpiScale(32));
}

void CTitleBar::EnsureResources()
{
	const bool mica = ui::MicaTitleBars();
	if (m_fontDpi == g_screenDpi && m_font && m_bFontMica == mica)
		return;
	m_fontDpi = g_screenDpi;
	m_bFontMica = mica;
	static const bool buffered = SUCCEEDED(::BufferedPaintInit());
	(void) buffered;
	if (m_font) ::DeleteObject(m_font);
	if (m_glyphFont) ::DeleteObject(m_glyphFont);
	if (m_icon) ::DestroyIcon(m_icon);

	LOGFONTA lf = {};
	lf.lfHeight = -DpiScale(12);
	lf.lfWeight = FW_NORMAL;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = mica ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY;
	lstrcpynA(lf.lfFaceName, ui::UiFaceName(), LF_FACESIZE);
	m_font = ::CreateFontIndirectA(&lf);

	// The caption glyphs Windows itself uses.
	lf.lfHeight = -DpiScale(10);
	lstrcpynA(lf.lfFaceName, HaveFont("Segoe Fluent Icons") ? "Segoe Fluent Icons" : "Segoe MDL2 Assets", LF_FACESIZE);
	m_glyphFont = ::CreateFontIndirectA(&lf);

	const int size = ::GetSystemMetricsForDpi(SM_CXSMICON, static_cast<UINT>(g_screenDpi));
	m_icon = static_cast<HICON>(::LoadImage(AfxGetResourceHandle(), MAKEINTRESOURCE(IDR_MAINFRAME),
	                                        IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

/////////////////////////////////////////////////////////////////////////////
// The menu

void CTitleBar::SetBarMenu(HMENU hMenu)
{
	m_hMenu = hMenu;
	if (hMenu)
	{
		// A maximized room window adds its own window menu and minimize,
		// restore and close items to the frame menu; the bar has its own.
		MENUITEMINFO mii = { sizeof(mii) };
		mii.fMask = MIIM_FTYPE | MIIM_BITMAP | MIIM_SUBMENU;
		if (::GetMenuItemCount(hMenu) > 0 && ::GetMenuItemInfo(hMenu, 0, TRUE, &mii)
			&& mii.hSubMenu && ((mii.fType & MFT_BITMAP) || mii.hbmpItem))
			::RemoveMenu(hMenu, 0, MF_BYPOSITION);	// not DeleteMenu: it belongs to the room
		for (int i = ::GetMenuItemCount(hMenu) - 1; i >= 0; i--)
		{
			const UINT id = ::GetMenuItemID(hMenu, i);
			if (id == SC_MINIMIZE || id == SC_RESTORE || id == SC_CLOSE)
				::RemoveMenu(hMenu, i, MF_BYPOSITION);
		}
	}
	Refresh();
}

void CTitleBar::Refresh()
{
	if (GetSafeHwnd())
		Invalidate(FALSE);
}

int CTitleBar::ItemCount() const
{
	return m_hMenu ? ::GetMenuItemCount(m_hMenu) : 0;
}

CString CTitleBar::ItemText(int i) const
{
	char text[128] = "";
	if (m_hMenu)
		::GetMenuStringA(m_hMenu, i, text, sizeof(text), MF_BYPOSITION);
	return text;
}

CRect CTitleBar::IconRect() const
{
	CRect client;
	GetClientRect(&client);
	return CRect(DpiScale(4), 0, DpiScale(4) + DpiScale(16) + DpiScale(16), client.bottom);
}

int CTitleBar::ButtonWidth() const
{
	return DpiScale(46);
}

CRect CTitleBar::ButtonRect(int hit) const
{
	CRect client;
	GetClientRect(&client);
	const int w = ButtonWidth();
	const int index = hit == HTCLOSE ? 0 : hit == HTMAXBUTTON ? 1 : 2;	// from the right
	return CRect(client.right - (index + 1) * w, 0, client.right - index * w, client.bottom);
}

// Lays the menus out from the icon; those that would run into the window
// buttons go in a » menu at the end. Returns how many are shown.
int CTitleBar::Layout(std::vector<CRect>* items, CRect* overflow)
{
	CRect client;
	GetClientRect(&client);
	EnsureResources();
	CClientDC dc(this);
	HGDIOBJ old = dc.SelectObject(m_font);
	const int count = ItemCount();
	std::vector<int> widths(count);
	int total = 0;
	for (int i = 0; i < count; i++)
	{
		CString text = ItemText(i);
		CRect measure(0, 0, 0, 0);
		dc.DrawText(text, &measure, DT_CALCRECT | DT_SINGLELINE);
		widths[i] = text.IsEmpty() ? 0 : measure.Width() + DpiScale(20);
		total += widths[i];
	}
	CRect chevron(0, 0, 0, 0);
	dc.DrawText("\xBB", &chevron, DT_CALCRECT | DT_SINGLELINE);
	dc.SelectObject(old);

	const int left = IconRect().right + DpiScale(2);
	const int limit = ButtonRect(HTMINBUTTON).left - DpiScale(8);
	const int chevronWidth = chevron.Width() + DpiScale(20);
	const bool fits = left + total <= limit;
	int x = left, visible = 0;
	if (items) items->assign(count, CRect(0, 0, 0, 0));
	for (; visible < count; visible++)
	{
		if (!fits && x + widths[visible] > limit - chevronWidth)
			break;
		if (items) (*items)[visible] = CRect(x, DpiScale(4), x + widths[visible], client.bottom - DpiScale(4));
		x += widths[visible];
	}
	if (overflow)
		*overflow = visible < count ? CRect(x, DpiScale(4), x + chevronWidth, client.bottom - DpiScale(4)) : CRect(0, 0, 0, 0);
	return visible;
}

CRect CTitleBar::ItemRect(int item)
{
	std::vector<CRect> items;
	CRect overflow;
	const int visible = Layout(&items, &overflow);
	if (item >= visible)
		return overflow;
	return item >= 0 ? items[item] : CRect(0, 0, 0, 0);
}

// The menu delta places along (the » menu counts as one), wrapping around.
int CTitleBar::StepItem(int item, int delta)
{
	const int count = ItemCount();
	const int visible = Layout(NULL, NULL);
	const int slots = visible + (visible < count ? 1 : 0);
	if (slots <= 0)
		return -1;
	int slot = item >= visible ? visible : item;
	slot = ((slot + delta) % slots + slots) % slots;
	return slot >= visible ? count : slot;
}

int CTitleBar::ItemAt(CPoint client)
{
	std::vector<CRect> items;
	CRect overflow;
	const int visible = Layout(&items, &overflow);
	CRect bar;
	GetClientRect(&bar);
	for (int i = 0; i <= visible; i++)
	{
		CRect rect = i < visible ? items[i] : overflow;
		rect.top = 0;
		rect.bottom = bar.bottom;
		if (!rect.IsRectEmpty() && rect.PtInRect(client))
			return i < visible ? i : ItemCount();
	}
	return -1;
}

int CTitleBar::MnemonicItem(UINT ch) const
{
	const UINT wanted = UpperKey(ch);
	for (int i = 0; i < ItemCount(); i++)
	{
		CString text = ItemText(i);
		for (int k = 0; k + 1 < text.GetLength(); k++)
		{
			if (text[k] != '&') continue;
			if (text[k + 1] == '&') { k++; continue; }
			const UINT key = UpperKey(static_cast<unsigned char>(text[k + 1]));
			if (key == wanted)
				return i;
			break;
		}
	}
	return -1;
}

/////////////////////////////////////////////////////////////////////////////
// What the frame asks

int CTitleBar::FrameHit(CPoint screen)
{
	if (!GetSafeHwnd() || !IsWindowVisible())
		return HTNOWHERE;
	CRect window;
	GetWindowRect(&window);
	if (!window.PtInRect(screen))
		return HTNOWHERE;
	CPoint point = screen;
	ScreenToClient(&point);
	for (int hit : kButtons)
		if (ButtonRect(hit).PtInRect(point))
			return hit;
	if (IconRect().PtInRect(point) || ItemAt(point) >= 0)
		return HTCLIENT;
	return HTCAPTION;
}

void CTitleBar::SetHotButton(int hit)
{
	if (hit != m_hotButton)
	{
		m_hotButton = hit;
		Refresh();
	}
}

void CTitleBar::SetPressedButton(int hit)
{
	if (hit != m_pressed)
	{
		m_pressed = hit;
		Refresh();
	}
}

void CTitleBar::SetActive(bool bActive)
{
	if (bActive != m_bActive)
	{
		m_bActive = bActive;
		Refresh();
	}
}

/////////////////////////////////////////////////////////////////////////////
// Painting

// Mica: the frame is extended under the bar, and Windows draws its backdrop
// there wherever the bar leaves pixels transparent.
void CTitleBar::UpdateBackdrop()
{
	const bool mica = ui::MicaTitleBars();
	CRect bar;
	GetWindowRect(&bar);
	GetParent()->ScreenToClient(&bar);
	const int extended = mica ? max(0, (int) bar.bottom) : 0;
	if (mica == m_bMica && extended == m_extended)
		return;
	m_bMica = mica;
	m_extended = extended;
	MARGINS margins = { 0, 0, extended, 0 };
	::DwmExtendFrameIntoClientArea(GetParent()->GetSafeHwnd(), &margins);
}

void CTitleBar::OnPaint()
{
	CPaintDC paint(this);
	EnsureResources();
	UpdateBackdrop();
	CRect client;
	GetClientRect(&client);
	if (client.IsRectEmpty())
		return;
	const int width = client.Width(), height = client.Height();
	CDC dc;
	dc.CreateCompatibleDC(&paint);

	if (!m_bMica)
	{
		CBitmap bitmap;
		bitmap.CreateCompatibleBitmap(&paint, width, height);
		CBitmap* oldBitmap = dc.SelectObject(&bitmap);
		Render(dc, client, ui::Face());
		paint.BitBlt(0, 0, width, height, &dc, 0, 0, SRCCOPY);
		dc.SelectObject(oldBitmap);
		return;
	}

	// Drawn once on black and once on white: where the two differ, the
	// backdrop shows through, by as much as they differ. On black, the
	// colours are already premultiplied by their opacity.
	BITMAPINFO info = {};
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = width;
	info.bmiHeader.biHeight = -height;		// top-down
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	void* onBlack = NULL;
	void* onWhite = NULL;
	HBITMAP black = ::CreateDIBSection(paint.m_hDC, &info, DIB_RGB_COLORS, &onBlack, NULL, 0);
	HBITMAP white = ::CreateDIBSection(paint.m_hDC, &info, DIB_RGB_COLORS, &onWhite, NULL, 0);
	if (black && white)
	{
		HGDIOBJ oldBitmap = dc.SelectObject(black);
		Render(dc, client, RGB(0, 0, 0));
		dc.SelectObject(white);
		Render(dc, client, RGB(255, 255, 255));
		dc.SelectObject(oldBitmap);
		::GdiFlush();
		BYTE* out = static_cast<BYTE*>(onBlack);
		const BYTE* w = static_cast<const BYTE*>(onWhite);
		for (int i = 0; i < width * height; i++, out += 4, w += 4)
		{
			int alpha = 0;
			for (int c = 0; c < 3; c++)
				alpha = max(alpha, 255 - (w[c] - out[c]));
			alpha = min(255, max(0, alpha));
			for (int c = 0; c < 3; c++)
				out[c] = static_cast<BYTE>(min((int) out[c], alpha));
			out[3] = static_cast<BYTE>(alpha);
		}
		// Buffered painting keeps the alpha when it reaches the window.
		BP_PAINTPARAMS params = { sizeof(params) };
		HDC target = NULL;
		HPAINTBUFFER buffer = ::BeginBufferedPaint(paint.m_hDC, &client, BPBF_TOPDOWNDIB, &params, &target);
		if (buffer)
		{
			RGBQUAD* bits = NULL;
			int row = 0;
			if (SUCCEEDED(::GetBufferedPaintBits(buffer, &bits, &row)) && bits && row >= width)
				for (int y = 0; y < height; y++)
					memcpy(bits + y * row, static_cast<const BYTE*>(onBlack) + y * width * 4, width * 4);
			::EndBufferedPaint(buffer, TRUE);
		}
	}
	if (black) ::DeleteObject(black);
	if (white) ::DeleteObject(white);
}

// The bar on a background of this colour: the theme's, or black or white for Mica.
void CTitleBar::Render(CDC& dc, const CRect& client, COLORREF back)
{
	const COLORREF text = ui::FaceText();
	const COLORREF quiet = ui::Mix(text, back, m_bActive ? 35 : 55);
	Fill(dc, client, back);
	dc.SetBkMode(TRANSPARENT);

	// The icon.
	if (m_icon)
	{
		const int size = ::GetSystemMetricsForDpi(SM_CXSMICON, static_cast<UINT>(g_screenDpi));
		CRect icon = IconRect();
		::DrawIconEx(dc.m_hDC, icon.left + (icon.Width() - size) / 2, (client.Height() - size) / 2,
		             m_icon, size, size, 0, NULL, DI_NORMAL);
	}

	// The menus, and » for those that do not fit.
	HGDIOBJ oldFont = dc.SelectObject(m_font);
	int right = IconRect().right;
	std::vector<CRect> items;
	CRect overflow;
	const int count = ItemCount();
	const int visible = Layout(&items, &overflow);
	for (int i = 0; i <= visible && i <= count; i++)
	{
		const bool more = i == visible;
		if (more && visible >= count)
			break;
		CRect item = more ? overflow : items[i];
		if (item.IsRectEmpty())
			continue;
		right = item.right;
		const bool open = more ? m_openItem >= visible : i == m_openItem;
		const bool hot = more ? (m_hotItem == count || m_keyItem >= visible) : (i == m_hotItem || i == m_keyItem);
		if (open)
			FillRound(dc, item, ui::Mix(back, text, 16), DpiScale(8));
		else if (hot)
			FillRound(dc, item, ui::Mix(back, text, 9), DpiScale(8));
		dc.SetTextColor(m_bActive ? text : quiet);
		dc.DrawText(more ? CString("\xBB") : ItemText(i), &item,
		            DT_SINGLELINE | DT_CENTER | DT_VCENTER | (m_bCues ? 0 : DT_HIDEPREFIX));
	}

	// The window title, centred in the bar as Windows 11 apps with menus in
	// the title bar have it, in a quieter colour than the menus, and moved
	// over (or shortened, or left out) rather than crowd them.
	CRect space(right + DpiScale(32), 0, ButtonRect(HTMINBUTTON).left - DpiScale(16), client.bottom);
	if (space.Width() > DpiScale(64))
	{
		CString caption;
		GetParent()->GetWindowText(caption);
		CRect measure(0, 0, 0, 0);
		dc.DrawText(caption, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
		const int width = min(measure.Width(), space.Width());
		int left = (client.Width() - width) / 2;
		left = max(left, space.left);
		left = min(left, space.right - width);
		CRect title(left, 0, left + width, client.bottom);
		dc.SetTextColor(m_bActive ? ui::Mix(text, back, 20) : quiet);
		dc.DrawText(caption, &title, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
	}

	// Minimize, maximize or restore, and close.
	dc.SelectObject(m_glyphFont);
	const bool zoomed = GetParent()->IsZoomed() != FALSE;
	for (int hit : kButtons)
	{
		CRect rect = ButtonRect(hit);
		COLORREF glyph = m_bActive ? text : quiet;
		if (hit == HTCLOSE && (m_hotButton == hit || m_pressed == hit))
		{
			Fill(dc, rect, m_pressed == hit ? RGB(200, 64, 52) : RGB(196, 43, 28));
			glyph = RGB(255, 255, 255);
		}
		else if (m_pressed == hit)
			Fill(dc, rect, ui::Mix(back, text, 18));
		else if (m_hotButton == hit)
			Fill(dc, rect, ui::Mix(back, text, 10));
		const wchar_t symbol = hit == HTMINBUTTON ? 0xE921 : hit == HTCLOSE ? 0xE8BB : zoomed ? 0xE923 : 0xE922;
		dc.SetTextColor(glyph);
		::DrawTextW(dc.m_hDC, &symbol, 1, &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
	}
	dc.SelectObject(oldFont);
}

/////////////////////////////////////////////////////////////////////////////
// The mouse

LRESULT CTitleBar::OnNcHitTest(CPoint point)
{
	// The top edge resizes, and the caption and its buttons belong to the frame.
	CPoint client = point;
	ScreenToClient(&client);
	if (!GetParent()->IsZoomed() && client.y < ResizeBorder())
		return HTTRANSPARENT;
	return FrameHit(point) == HTCLIENT ? HTCLIENT : HTTRANSPARENT;
}

void CTitleBar::OnMouseMove(UINT, CPoint point)
{
	if (m_hotButton)
		SetHotButton(0);
	const int item = ItemAt(point);
	if (item != m_hotItem)
	{
		m_hotItem = item;
		Refresh();
	}
	if (!m_bTrackingLeave)
	{
		TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, m_hWnd, 0 };
		m_bTrackingLeave = ::TrackMouseEvent(&track) != FALSE;
	}
}

LRESULT CTitleBar::OnMouseLeave(WPARAM, LPARAM)
{
	m_bTrackingLeave = false;
	if (m_hotItem >= 0)
	{
		m_hotItem = -1;
		Refresh();
	}
	return 0;
}

void CTitleBar::OnLButtonDown(UINT, CPoint point)
{
	if (IconRect().PtInRect(point))
	{
		ShowWindowMenu();
		return;
	}
	const int item = ItemAt(point);
	if (item >= 0)
		TrackMenu(item, false);
}

void CTitleBar::OnLButtonDblClk(UINT nFlags, CPoint point)
{
	// As on a standard window, a double-click on the icon closes it.
	if (IconRect().PtInRect(point))
		GetParent()->PostMessage(WM_SYSCOMMAND, SC_CLOSE, 0);
	else
		OnLButtonDown(nFlags, point);
}

void CTitleBar::ShowWindowMenu()
{
	CWnd* frame = GetParent();
	HMENU menu = ::GetSystemMenu(frame->m_hWnd, FALSE);
	if (!menu)
		return;
	const bool zoomed = frame->IsZoomed() != FALSE, iconic = frame->IsIconic() != FALSE;
	::EnableMenuItem(menu, SC_RESTORE, MF_BYCOMMAND | (zoomed || iconic ? MF_ENABLED : MF_GRAYED));
	::EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
	::EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
	::EnableMenuItem(menu, SC_MINIMIZE, MF_BYCOMMAND | MF_ENABLED);
	::EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
	::SetMenuDefaultItem(menu, SC_CLOSE, FALSE);

	CRect icon = IconRect();
	ClientToScreen(&icon);
	// Owned by the bar, so the frame's command updating leaves it alone.
	const UINT cmd = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
	                                  icon.left, icon.bottom, 0, m_hWnd, NULL);
	if (cmd)
		frame->SendMessage(WM_SYSCOMMAND, cmd, 0);
}

/////////////////////////////////////////////////////////////////////////////
// Showing a menu, and moving to the next one with the mouse or the arrow keys

LRESULT CALLBACK CTitleBar::MenuHook(int code, WPARAM wParam, LPARAM lParam)
{
	CTitleBar* bar = s_pTracking;
	if (code == MSGF_MENU && bar)
	{
		MSG* msg = reinterpret_cast<MSG*>(lParam);
		switch (msg->message)
		{
		case WM_MOUSEMOVE:
		{
			CPoint point = msg->pt;
			if (point == bar->m_lastHookPoint)
				break;
			bar->m_lastHookPoint = point;
			bar->ScreenToClient(&point);
			const int item = bar->ItemAt(point);
			if (item >= 0 && item != bar->m_openItem)
			{
				bar->m_nextItem = item;
				bar->m_bNextByKeyboard = false;
				::EndMenu();
				return TRUE;
			}
			break;
		}
		case WM_LBUTTONDOWN:
		{
			CPoint point = msg->pt;
			bar->ScreenToClient(&point);
			if (bar->ItemAt(point) == bar->m_openItem)
			{
				bar->m_nextItem = -1;		// a click on the open menu's name closes it
				::EndMenu();
				return TRUE;
			}
			break;
		}
		case WM_KEYDOWN:
		{
			if (msg->wParam == VK_LEFT && !bar->m_bInSubmenu)
			{
				bar->m_nextItem = bar->StepItem(bar->m_openItem, -1);
				bar->m_bNextByKeyboard = true;
				::EndMenu();
				return TRUE;
			}
			if (msg->wParam == VK_RIGHT && !bar->m_bSelIsPopup)
			{
				bar->m_nextItem = bar->StepItem(bar->m_openItem, 1);
				bar->m_bNextByKeyboard = true;
				::EndMenu();
				return TRUE;
			}
			break;
		}
		}
	}
	return ::CallNextHookEx(bar ? bar->m_hHook : NULL, code, wParam, lParam);
}

void CTitleBar::NoteMenuSelect(UINT nFlags, HMENU hMenu)
{
	if (s_pTracking != this || (nFlags == 0xFFFF && !hMenu))
		return;
	m_bSelIsPopup = (nFlags & MF_POPUP) != 0;
	m_bInSubmenu = hMenu != m_hOpenPopup;
}

void CTitleBar::TrackMenu(int item, bool bKeyboard)
{
	if (s_pTracking || !m_hMenu)
		return;
	CWnd* frame = GetParent();
	m_nextItem = item;
	m_bNextByKeyboard = bKeyboard;
	while (m_nextItem >= 0 && m_nextItem <= ItemCount())
	{
		const int current = m_nextItem;
		const bool keyboard = m_bNextByKeyboard;
		m_nextItem = -1;
		m_openItem = current;
		m_hotItem = -1;
		Invalidate(FALSE);
		UpdateWindow();

		// The » menu holds the menus that do not fit (borrowed, not copied).
		HMENU overflowMenu = NULL;
		if (current == ItemCount())
		{
			overflowMenu = ::CreatePopupMenu();
			for (int i = Layout(NULL, NULL); i < ItemCount(); i++)
				::AppendMenuA(overflowMenu, MF_POPUP | MF_STRING,
				              reinterpret_cast<UINT_PTR>(::GetSubMenu(m_hMenu, i)), ItemText(i));
		}
		HMENU popup = overflowMenu ? overflowMenu : ::GetSubMenu(m_hMenu, current);
		if (!popup)
		{
			const UINT id = ::GetMenuItemID(m_hMenu, current);
			if (id != static_cast<UINT>(-1))
				frame->PostMessage(WM_COMMAND, id, 0);
			break;
		}

		CRect rect = ItemRect(current);
		ClientToScreen(&rect);
		TPMPARAMS params = { sizeof(params) };
		params.rcExclude = rect;
		m_hOpenPopup = popup;
		m_bSelIsPopup = m_bInSubmenu = false;
		m_lastHookPoint = CPoint(-1, -1);
		::GetCursorPos(&m_lastHookPoint);
		s_pTracking = this;
		m_hHook = ::SetWindowsHookEx(WH_MSGFILTER, MenuHook, NULL, ::GetCurrentThreadId());
		if (keyboard)
			frame->PostMessage(WM_KEYDOWN, VK_DOWN, 0);		// select the first item
		// Owned by the frame, so its commands and their enabling work as from a menu bar.
		::TrackPopupMenuEx(popup, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL | TPM_LEFTBUTTON,
		                   rect.left, rect.bottom, frame->m_hWnd, &params);
		if (m_hHook)
			::UnhookWindowsHookEx(m_hHook);
		m_hHook = NULL;
		s_pTracking = NULL;
		m_hOpenPopup = NULL;
		if (overflowMenu)
		{
			while (::GetMenuItemCount(overflowMenu) > 0)
				::RemoveMenu(overflowMenu, 0, MF_BYPOSITION);
			::DestroyMenu(overflowMenu);
		}
	}
	m_openItem = -1;
	m_bCues = false;
	Invalidate(FALSE);
}

/////////////////////////////////////////////////////////////////////////////
// The keyboard

bool CTitleBar::KeyMenu(UINT ch)
{
	if (!m_hMenu || !ItemCount())
		return false;
	if (ch == 0)
	{
		if (m_keyItem >= 0)
			LeaveKeyboardMode(true);
		else
			EnterKeyboardMode(0);
		return true;
	}
	const int item = MnemonicItem(ch);
	if (item < 0)
		return false;
	LeaveKeyboardMode(true);
	m_bCues = true;
	TrackMenu(item, true);
	return true;
}

void CTitleBar::EnterKeyboardMode(int item)
{
	HWND focus = ::GetFocus();
	if (focus != m_hWnd)
		m_hwndRestoreFocus = focus;
	m_keyItem = item;
	m_bCues = true;
	SetFocus();
	Refresh();
}

void CTitleBar::LeaveKeyboardMode(bool bRestoreFocus)
{
	if (m_keyItem < 0)
		return;
	m_keyItem = -1;
	m_bCues = false;
	Refresh();
	if (bRestoreFocus && m_hwndRestoreFocus && ::IsWindow(m_hwndRestoreFocus))
		::SetFocus(m_hwndRestoreFocus);
}

void CTitleBar::OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
{
	if (m_keyItem < 0)
	{
		CControlBar::OnKeyDown(nChar, nRepCnt, nFlags);
		return;
	}
	switch (nChar)
	{
	case VK_LEFT:
		m_keyItem = StepItem(m_keyItem, -1);
		Refresh();
		break;
	case VK_RIGHT:
		m_keyItem = StepItem(m_keyItem, 1);
		Refresh();
		break;
	case VK_DOWN:
	case VK_UP:
	case VK_RETURN:
	case VK_SPACE:
	{
		const int item = m_keyItem;
		LeaveKeyboardMode(true);
		m_bCues = true;
		TrackMenu(item, true);
		break;
	}
	case VK_ESCAPE:
		LeaveKeyboardMode(true);
		break;
	}
}

void CTitleBar::OnSysKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
{
	CControlBar::OnSysKeyDown(nChar, nRepCnt, nFlags);
}

void CTitleBar::OnChar(UINT nChar, UINT, UINT)
{
	if (m_keyItem < 0)
		return;
	const int item = MnemonicItem(nChar);
	if (item < 0)
	{
		::MessageBeep(0);
		return;
	}
	LeaveKeyboardMode(true);
	m_bCues = true;
	TrackMenu(item, true);
}

void CTitleBar::OnKillFocus(CWnd* pNewWnd)
{
	CControlBar::OnKillFocus(pNewWnd);
	if (m_keyItem >= 0)
	{
		m_keyItem = -1;
		m_bCues = false;
		Refresh();
	}
}

LRESULT CTitleBar::OnDpiChanged(WPARAM, LPARAM)
{
	m_fontDpi = 0;
	Refresh();
	return 0;
}

BEGIN_MESSAGE_MAP(CTitleBar, CControlBar)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_NCHITTEST()
	ON_WM_MOUSEMOVE()
	ON_MESSAGE(WM_MOUSELEAVE, OnMouseLeave)
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONDBLCLK()
	ON_WM_KEYDOWN()
	ON_WM_SYSKEYDOWN()
	ON_WM_CHAR()
	ON_WM_KILLFOCUS()
	ON_WM_GETDLGCODE()
	ON_MESSAGE(WM_CHAT_DPI_CHANGED, OnDpiChanged)
END_MESSAGE_MAP()
