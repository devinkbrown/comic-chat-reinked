// titlebar.h: the main window's own title bar, with the menus in it.
//
// The frame drops the standard caption and menu bar (CMainFrame handles
// WM_NCCALCSIZE and WM_NCHITTEST); this bar draws the icon, the menus, the
// title and the minimize, maximize and close buttons in one row. Empty space
// is the caption: it drags the window, double-clicks to maximize and shows
// the window menu on a right-click, and the maximize button shows the
// Windows 11 snap layouts. With Mica (ui::MicaTitleBars) the frame's backdrop
// shows through the bar: it is drawn with per-pixel transparency.
#pragma once
#include <vector>

class CTitleBar : public CControlBar
{
public:
	CTitleBar();
	virtual ~CTitleBar();

	BOOL	Create(CFrameWnd* pFrame, UINT nID);
	static int ResizeBorder();		// the resizing edge, at the window's DPI

	// The menu shown in the bar (the frame no longer has one).
	void	SetBarMenu(HMENU hMenu);
	HMENU	BarMenu() const { return m_hMenu; }
	void	Refresh();						// after the menu or the title changed

	// For the frame: what a point on the screen is (HTCAPTION, HTMINBUTTON,
	// HTMAXBUTTON, HTCLOSE, HTCLIENT for the icon and menus, or HTNOWHERE).
	int		FrameHit(CPoint screen);
	void	SetHotButton(int hit);
	void	SetPressedButton(int hit);
	int		PressedButton() const { return m_pressed; }
	void	SetActive(bool bActive);

	// Keyboard: Alt or F10 (0), or Alt and a letter. Returns false if no menu has that letter.
	bool	KeyMenu(UINT ch);
	void	NoteMenuSelect(UINT nFlags, HMENU hMenu);

	virtual CSize	CalcFixedLayout(BOOL bStretch, BOOL bHorz);
	virtual void	OnUpdateCmdUI(CFrameWnd* pTarget, BOOL bDisableIfNoHndler) {}

protected:
	HMENU		m_hMenu;
	int			m_hotItem;			// menu under the mouse
	int			m_openItem;			// menu being shown
	int			m_keyItem;			// menu highlighted from the keyboard
	int			m_hotButton;		// HTMINBUTTON, HTMAXBUTTON or HTCLOSE
	int			m_pressed;
	bool		m_bActive;
	bool		m_bCues;			// underline the access keys
	bool		m_bTrackingLeave;
	HWND		m_hwndRestoreFocus;

	// While a menu is open.
	HMENU		m_hOpenPopup;
	int			m_nextItem;
	bool		m_bNextByKeyboard;
	bool		m_bSelIsPopup;
	bool		m_bInSubmenu;
	CPoint		m_lastHookPoint;
	HHOOK		m_hHook;
	static CTitleBar* s_pTracking;
	static LRESULT CALLBACK MenuHook(int code, WPARAM wParam, LPARAM lParam);

	HFONT		m_font;
	HFONT		m_glyphFont;
	HICON		m_icon;
	int			m_fontDpi;
	bool		m_bFontMica;		// fonts made for Mica (no ClearType: it needs an opaque background)
	bool		m_bMica;			// the frame's Mica shows through the bar
	int			m_extended;			// how far the frame is extended into its client area

	void	EnsureResources();
	void	UpdateBackdrop();
	void	Render(CDC& dc, const CRect& client, COLORREF back);
	int		ItemCount() const;
	CString	ItemText(int i) const;
	CRect	IconRect() const;
	CRect	ItemRect(int i);		// ItemCount() is the overflow menu of those that do not fit
	int		Layout(std::vector<CRect>* items, CRect* overflow);
	int		StepItem(int item, int delta);
	CRect	ButtonRect(int hit) const;
	int		ItemAt(CPoint client);
	int		ButtonWidth() const;
	void	TrackMenu(int item, bool bKeyboard);
	void	ShowWindowMenu();
	void	EnterKeyboardMode(int item);
	void	LeaveKeyboardMode(bool bRestoreFocus);
	int		MnemonicItem(UINT ch) const;

	afx_msg void	OnPaint();
	afx_msg BOOL	OnEraseBkgnd(CDC*) { return TRUE; }
	afx_msg LRESULT	OnNcHitTest(CPoint point);
	afx_msg void	OnMouseMove(UINT nFlags, CPoint point);
	afx_msg LRESULT	OnMouseLeave(WPARAM, LPARAM);
	afx_msg void	OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void	OnLButtonDblClk(UINT nFlags, CPoint point);
	afx_msg void	OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
	afx_msg void	OnSysKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
	afx_msg void	OnChar(UINT nChar, UINT nRepCnt, UINT nFlags);
	afx_msg void	OnKillFocus(CWnd* pNewWnd);
	afx_msg UINT	OnGetDlgCode() { return DLGC_WANTALLKEYS; }
	afx_msg LRESULT	OnDpiChanged(WPARAM, LPARAM);
	DECLARE_MESSAGE_MAP()
};
