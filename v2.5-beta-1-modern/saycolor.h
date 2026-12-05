// saycolor.h: the text colour button beside the say box, and its palette.
//
// The palette offers the sixteen IRC colours (in their IRC numbering, so a
// colour picked here goes out as the same ^C code other clients show) and
// "Default", which takes the colour off.
#pragma once

class CRtfCtrl;
class CSayColorPalette;

class CSayColorButton : public CWnd
{
public:
	CSayColorButton();
	BOOL	Create(CWnd* pParent, UINT nID, CRtfCtrl* pTarget);
	void	SetColor(COLORREF cr, bool bDefault);
	void	OpenPalette();				// also Ctrl+K and Format > Color
	void	PaletteClosed(int nChoice);	// -2: nothing chosen, -1: default, 0-15: an IRC colour

protected:
	CRtfCtrl*			m_pTarget;
	CSayColorPalette*	m_pPalette;
	COLORREF			m_color;
	bool				m_bDefault;
	bool				m_bHot;
	DWORD				m_dwClosedAt;
	CToolTipCtrl		m_tip;

	afx_msg void	OnPaint();
	afx_msg BOOL	OnEraseBkgnd(CDC*) { return TRUE; }
	afx_msg void	OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void	OnMouseMove(UINT nFlags, CPoint point);
	afx_msg LRESULT	OnMouseLeave(WPARAM, LPARAM);
	virtual BOOL	PreTranslateMessage(MSG* pMsg);
	DECLARE_MESSAGE_MAP()
};
