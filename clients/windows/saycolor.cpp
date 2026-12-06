// saycolor.cpp: the text colour button beside the say box, and its palette.

#include "stdafx.h"
#include "rtfctrl.h"
#include "format.h"
#include "uitheme.h"
#include "dpiscale.h"
#include "saycolor.h"

namespace {

// The IRC colour names, by colour number.
const char* const kColorNames[16] = {
	"White", "Black", "Navy", "Green", "Red", "Maroon", "Purple", "Olive",
	"Yellow", "Lime", "Teal", "Aqua", "Blue", "Fuchsia", "Grey", "Silver",
};

const int kDefault = 16;	// the "Default" row, after the sixteen swatches
const int kNone = -2;

HFONT MakeFont(int height, int weight)
{
	LOGFONTA lf = {};
	lf.lfHeight = -DpiScale(height);
	lf.lfWeight = weight;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lstrcpynA(lf.lfFaceName, ui::UiFaceName(), LF_FACESIZE);
	return ::CreateFontIndirectA(&lf);
}

void FillSolid(CDC& dc, const CRect& rect, COLORREF color)
{
	dc.FillSolidRect(&rect, color);
}

void Frame(CDC& dc, CRect rect, COLORREF color, int width)
{
	for (int i = 0; i < width; ++i) {
		CBrush brush(color);
		dc.FrameRect(&rect, &brush);
		rect.DeflateRect(1, 1);
	}
}

} // namespace

/////////////////////////////////////////////////////////////////////////////
// The palette: a small popup above the button.

class CSayColorPalette : public CWnd
{
public:
	CSayColorPalette(CSayColorButton* pButton, int nCurrent)
		: m_pButton(pButton), m_nCurrent(nCurrent), m_nHot(nCurrent >= 0 ? nCurrent : kDefault) {}

	BOOL Open(const CRect& anchor)
	{
		const int margin = DpiScale(8), swatch = DpiScale(20), gap = DpiScale(4);
		const int width = 2 * margin + 8 * swatch + 7 * gap;
		const int height = margin + 2 * swatch + gap + 2 * gap + DpiScale(24) + margin;

		// Above the say box if it fits on the monitor, otherwise below.
		MONITORINFO mi = { sizeof(mi) };
		GetMonitorInfo(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &mi);
		int x = anchor.right - width, y = anchor.top - height - DpiScale(2);
		if (y < mi.rcWork.top) y = anchor.bottom + DpiScale(2);
		if (x < mi.rcWork.left) x = mi.rcWork.left;

		CString cls = AfxRegisterWndClass(CS_DROPSHADOW, ::LoadCursor(NULL, IDC_ARROW));
		if (!CreateEx(WS_EX_TOOLWINDOW, cls, "Text colour", WS_POPUP | WS_BORDER,
		              x, y, width, height, AfxGetMainWnd()->GetSafeHwnd(), NULL))
			return FALSE;
		m_font = MakeFont(9, FW_NORMAL);
		ShowWindow(SW_SHOW);
		SetFocus();
		return TRUE;
	}

	void Close(int nChoice, bool bRefocus)
	{
		if (m_bDone) return;
		m_bDone = true;
		CSayColorButton* pButton = m_pButton;
		DestroyWindow();					// deletes this
		pButton->PaletteClosed(bRefocus ? nChoice : kNone - 1);
	}

protected:
	CSayColorButton*	m_pButton;
	int					m_nCurrent;		// -1: default
	int					m_nHot;
	bool				m_bDone = false;
	HFONT				m_font = NULL;

	CRect ItemRect(int n) const
	{
		CRect client;
		GetClientRect(&client);
		const int margin = DpiScale(8), swatch = DpiScale(20), gap = DpiScale(4);
		if (n == kDefault)
			return CRect(margin, margin + 2 * swatch + 3 * gap,
			             client.right - margin, margin + 2 * swatch + 3 * gap + DpiScale(24));
		const int col = n % 8, row = n / 8;
		const int left = margin + col * (swatch + gap), top = margin + row * (swatch + gap);
		return CRect(left, top, left + swatch, top + swatch);
	}

	int HitTest(CPoint point) const
	{
		for (int n = 0; n <= kDefault; ++n)
			if (ItemRect(n).PtInRect(point))
				return n;
		return -1;
	}

	void SetHot(int n)
	{
		if (n != m_nHot && n >= 0) {
			m_nHot = n;
			Invalidate(FALSE);
		}
	}

	afx_msg BOOL OnEraseBkgnd(CDC*) { return TRUE; }

	afx_msg void OnPaint()
	{
		CPaintDC paint(this);
		CRect client;
		GetClientRect(&client);
		CDC dc;
		dc.CreateCompatibleDC(&paint);
		CBitmap bitmap;
		bitmap.CreateCompatibleBitmap(&paint, client.Width(), client.Height());
		CBitmap* pOld = dc.SelectObject(&bitmap);

		const COLORREF face = ui::Window(), text = ui::WindowText();
		const COLORREF accent = ui::Highlight();
		FillSolid(dc, client, face);

		for (int n = 0; n < 16; ++n) {
			CRect rect = ItemRect(n);
			if (n == m_nHot || n == m_nCurrent) {
				CRect ring = rect;
				ring.InflateRect(DpiScale(2), DpiScale(2));
				Frame(dc, ring, n == m_nHot ? accent : text, DpiScale(2) > 1 ? 2 : 1);
			}
			FillSolid(dc, rect, GetRBGColor((BYTE) n));
			Frame(dc, rect, ui::Mix(GetRBGColor((BYTE) n), text, 35), 1);
		}

		// The default row, which also names the colour under the mouse.
		CRect row = ItemRect(kDefault);
		if (m_nHot == kDefault)
			FillSolid(dc, row, ui::Mix(face, accent, 18));
		Frame(dc, row, m_nHot == kDefault ? accent : ui::Mix(face, text, 25), 1);
		HGDIOBJ oldFont = dc.SelectObject(m_font);
		dc.SetBkMode(TRANSPARENT);
		CRect label = row;
		label.DeflateRect(DpiScale(8), 0);
		dc.SetTextColor(text);
		dc.DrawText(m_nCurrent < 0 ? CString("Default (in use)") : CString("Default"),
		            &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		if (m_nHot >= 0 && m_nHot < 16) {
			CString name;
			name.Format("%s  (%d)", kColorNames[m_nHot], m_nHot);
			dc.SetTextColor(ui::Mix(text, face, 35));
			dc.DrawText(name, &label, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
		}
		dc.SelectObject(oldFont);

		paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
		dc.SelectObject(pOld);
	}

	afx_msg void OnMouseMove(UINT, CPoint point) { SetHot(HitTest(point)); }

	afx_msg void OnLButtonUp(UINT, CPoint point)
	{
		const int n = HitTest(point);
		if (n >= 0)
			Close(n == kDefault ? -1 : n, true);
	}

	afx_msg void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
	{
		int n = m_nHot;
		switch (nChar) {
		case VK_ESCAPE:	Close(kNone, true); return;
		case VK_RETURN:
		case VK_SPACE:	Close(n == kDefault ? -1 : n, true); return;
		case VK_LEFT:	n = n == kDefault ? 15 : (n % 8 == 0 ? n + 7 : n - 1); break;
		case VK_RIGHT:	n = n == kDefault ? 0 : (n % 8 == 7 ? n - 7 : n + 1); break;
		case VK_UP:		n = n == kDefault ? 8 : (n < 8 ? kDefault : n - 8); break;
		case VK_DOWN:	n = n == kDefault ? 0 : (n >= 8 ? kDefault : n + 8); break;
		case VK_HOME:	n = 0; break;
		case VK_END:	n = kDefault; break;
		default:
			// The number keys pick a colour directly, as in an IRC client.
			if (nChar >= '0' && nChar <= '9') { Close(nChar - '0', true); return; }
			CWnd::OnKeyDown(nChar, nRepCnt, nFlags);
			return;
		}
		SetHot(n);
	}

	afx_msg UINT OnGetDlgCode() { return DLGC_WANTALLKEYS; }

	afx_msg void OnActivate(UINT nState, CWnd* pOther, BOOL bMinimized)
	{
		CWnd::OnActivate(nState, pOther, bMinimized);
		if (nState == WA_INACTIVE)
			Close(kNone, false);
	}

	afx_msg void OnDestroy()
	{
		if (m_font) ::DeleteObject(m_font);
		m_font = NULL;
		CWnd::OnDestroy();
	}

	virtual void PostNcDestroy() { delete this; }

	DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(CSayColorPalette, CWnd)
	ON_WM_ERASEBKGND()
	ON_WM_PAINT()
	ON_WM_MOUSEMOVE()
	ON_WM_LBUTTONUP()
	ON_WM_KEYDOWN()
	ON_WM_GETDLGCODE()
	ON_WM_ACTIVATE()
	ON_WM_DESTROY()
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// The button.

CSayColorButton::CSayColorButton()
	: m_pTarget(NULL), m_pPalette(NULL), m_color(0), m_bDefault(true), m_bHot(false), m_dwClosedAt(0)
{
}

BOOL CSayColorButton::Create(CWnd* pParent, UINT nID, CRtfCtrl* pTarget)
{
	m_pTarget = pTarget;
	CString cls = AfxRegisterWndClass(0, ::LoadCursor(NULL, IDC_HAND));
	if (!CWnd::Create(cls, "", WS_CHILD | WS_VISIBLE, CRect(0, 0, 0, 0), pParent, nID))
		return FALSE;
	if (m_tip.Create(this)) {
		m_tip.AddTool(this, "Text colour (Ctrl+K)");
		m_tip.Activate(TRUE);
	}
	return TRUE;
}

void CSayColorButton::SetColor(COLORREF cr, bool bDefault)
{
	if (cr != m_color || bDefault != m_bDefault) {
		m_color = cr;
		m_bDefault = bDefault;
		if (GetSafeHwnd())
			Invalidate(FALSE);
	}
}

BOOL CSayColorButton::PreTranslateMessage(MSG* pMsg)
{
	if (m_tip.GetSafeHwnd())
		m_tip.RelayEvent(pMsg);
	return CWnd::PreTranslateMessage(pMsg);
}

void CSayColorButton::OnPaint()
{
	CPaintDC paint(this);
	CRect client;
	GetClientRect(&client);
	CDC dc;
	dc.CreateCompatibleDC(&paint);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&paint, client.Width(), client.Height());
	CBitmap* pOld = dc.SelectObject(&bitmap);

	const COLORREF face = ui::Window(), text = ui::WindowText();
	FillSolid(dc, client, face);
	CRect body = client;
	body.DeflateRect(DpiScale(3), DpiScale(2));
	if (m_bHot || m_pPalette) {
		FillSolid(dc, body, ui::Mix(face, ui::Highlight(), m_pPalette ? 28 : 16));
		Frame(dc, body, ui::Mix(face, ui::Highlight(), 60), 1);
	}

	// An "A" over a bar in the colour being typed.
	HFONT font = MakeFont(11, FW_BOLD);
	HGDIOBJ oldFont = dc.SelectObject(font);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(m_bDefault ? text : m_color);
	// Centre the capital and the bar together in the button.
	TEXTMETRIC tm;
	dc.GetTextMetrics(&tm);
	const CSize ext = dc.GetTextExtent("A", 1);
	const int capHeight = tm.tmAscent - tm.tmInternalLeading;
	const int barWidth = DpiScale(14), barHeight = DpiScale(3), gap = DpiScale(2);
	const int top = body.top + (body.Height() - (capHeight + gap + barHeight)) / 2;
	dc.TextOut(body.CenterPoint().x - ext.cx / 2, top - tm.tmInternalLeading, "A", 1);
	dc.SelectObject(oldFont);
	::DeleteObject(font);

	const int barTop = top + capHeight + gap;
	CRect bar(body.CenterPoint().x - barWidth / 2, barTop,
	          body.CenterPoint().x + barWidth / 2, barTop + barHeight);
	FillSolid(dc, bar, m_bDefault ? text : m_color);
	Frame(dc, bar, ui::Mix(m_bDefault ? text : m_color, text, 30), 1);

	paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	dc.SelectObject(pOld);
}

void CSayColorButton::OnLButtonDown(UINT, CPoint)
{
	// A click on the button while the palette is open only closes it.
	if (m_pPalette || GetTickCount() - m_dwClosedAt < 300)
		return;
	OpenPalette();
}

void CSayColorButton::OnMouseMove(UINT, CPoint)
{
	if (!m_bHot) {
		m_bHot = true;
		TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, m_hWnd, 0 };
		::TrackMouseEvent(&track);
		Invalidate(FALSE);
	}
}

LRESULT CSayColorButton::OnMouseLeave(WPARAM, LPARAM)
{
	m_bHot = false;
	Invalidate(FALSE);
	return 0;
}

void CSayColorButton::OpenPalette()
{
	if (m_pPalette || !m_pTarget)
		return;

	// The colour of the selection (or of the caret), as an IRC colour number.
	int current = -1;
	CHARFORMAT cf = { sizeof(cf) };
	const DWORD consistent = m_pTarget->GetSelectionCharFormat(cf);
	if ((consistent & CFM_COLOR) && !(cf.dwEffects & CFE_AUTOCOLOR) && cf.crTextColor != m_pTarget->m_crTextColor)
		for (int n = 0; n < 16; ++n)
			if (GetRBGColor((BYTE) n) == cf.crTextColor)
				current = n;

	// Keep the selection when the say box gets the focus back.
	m_pTarget->m_bColorWnd = TRUE;
	m_pTarget->m_bSelectAll = FALSE;

	CRect anchor;
	GetParent()->GetWindowRect(&anchor);
	m_pPalette = new CSayColorPalette(this, current);
	Invalidate(FALSE);
	if (!m_pPalette->Open(anchor)) {
		delete m_pPalette;
		m_pPalette = NULL;
		m_pTarget->m_bColorWnd = FALSE;
	}
}

void CSayColorButton::PaletteClosed(int nChoice)
{
	m_pPalette = NULL;
	m_dwClosedAt = GetTickCount();
	Invalidate(FALSE);
	if (!m_pTarget || !m_pTarget->GetSafeHwnd())
		return;

	if (nChoice >= -1 && nChoice < 16) {
		CHARFORMAT cf = { sizeof(cf) };
		cf.dwMask = CFM_COLOR;
		cf.dwEffects = 0;
		cf.crTextColor = nChoice < 0 ? m_pTarget->m_crTextColor : GetRBGColor((BYTE) nChoice);
		m_pTarget->SetSelectionCharFormat(cf);
		SetColor(cf.crTextColor, nChoice < 0);
	}
	if (nChoice >= -2)
		m_pTarget->SetFocus();		// not when another window took the focus
	m_pTarget->m_bColorWnd = FALSE;
}

BEGIN_MESSAGE_MAP(CSayColorButton, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
	ON_MESSAGE(WM_MOUSELEAVE, OnMouseLeave)
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// Bold, italic and underline toggles.

CSayFormatButton::CSayFormatButton()
	: m_kind(Bold), m_bChecked(false), m_bHot(false)
{
}

BOOL CSayFormatButton::Create(CWnd* pParent, UINT nID, Kind kind)
{
	m_kind = kind;
	CString cls = AfxRegisterWndClass(0, ::LoadCursor(NULL, IDC_HAND));
	if (!CWnd::Create(cls, "", WS_CHILD | WS_VISIBLE, CRect(0, 0, 0, 0), pParent, nID))
		return FALSE;
	static const char* const tips[] = { "Bold (Ctrl+B)", "Italic (Ctrl+I)", "Underline (Ctrl+U)" };
	if (m_tip.Create(this)) {
		m_tip.AddTool(this, tips[kind]);
		m_tip.Activate(TRUE);
	}
	return TRUE;
}

void CSayFormatButton::SetChecked(bool bChecked)
{
	if (bChecked != m_bChecked) {
		m_bChecked = bChecked;
		if (GetSafeHwnd())
			Invalidate(FALSE);
	}
}

BOOL CSayFormatButton::PreTranslateMessage(MSG* pMsg)
{
	if (m_tip.GetSafeHwnd())
		m_tip.RelayEvent(pMsg);
	return CWnd::PreTranslateMessage(pMsg);
}

void CSayFormatButton::OnPaint()
{
	CPaintDC paint(this);
	CRect client;
	GetClientRect(&client);
	CDC dc;
	dc.CreateCompatibleDC(&paint);
	CBitmap bitmap;
	bitmap.CreateCompatibleBitmap(&paint, client.Width(), client.Height());
	CBitmap* pOld = dc.SelectObject(&bitmap);

	const COLORREF face = ui::Window(), text = ui::WindowText();
	FillSolid(dc, client, face);
	CRect body = client;
	body.DeflateRect(DpiScale(2), DpiScale(2));
	if (m_bChecked || m_bHot) {
		FillSolid(dc, body, ui::Mix(face, ui::Highlight(), m_bChecked ? 30 : 14));
		Frame(dc, body, ui::Mix(face, ui::Highlight(), m_bChecked ? 80 : 50), 1);
	}

	LOGFONTA lf = {};
	lf.lfHeight = -DpiScale(13);
	lf.lfWeight = m_kind == Bold ? FW_HEAVY : FW_SEMIBOLD;
	lf.lfItalic = m_kind == Italic;
	lf.lfUnderline = m_kind == Underline;
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lstrcpynA(lf.lfFaceName, m_kind == Italic ? "Georgia" : ui::UiFaceName(), LF_FACESIZE);
	HFONT font = ::CreateFontIndirectA(&lf);
	HGDIOBJ oldFont = dc.SelectObject(font);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(text);
	static const char letters[] = { 'B', 'I', 'U' };
	dc.DrawText(&letters[m_kind], 1, &body, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	dc.SelectObject(oldFont);
	::DeleteObject(font);

	paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
	dc.SelectObject(pOld);
}

void CSayFormatButton::OnLButtonDown(UINT, CPoint)
{
	GetParent()->SendMessage(WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(), BN_CLICKED), (LPARAM) m_hWnd);
}

void CSayFormatButton::OnMouseMove(UINT, CPoint)
{
	if (!m_bHot) {
		m_bHot = true;
		TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, m_hWnd, 0 };
		::TrackMouseEvent(&track);
		Invalidate(FALSE);
	}
}

LRESULT CSayFormatButton::OnMouseLeave(WPARAM, LPARAM)
{
	m_bHot = false;
	Invalidate(FALSE);
	return 0;
}

BEGIN_MESSAGE_MAP(CSayFormatButton, CWnd)
	ON_WM_PAINT()
	ON_WM_ERASEBKGND()
	ON_WM_LBUTTONDOWN()
	ON_WM_MOUSEMOVE()
	ON_MESSAGE(WM_MOUSELEAVE, OnMouseLeave)
END_MESSAGE_MAP()
