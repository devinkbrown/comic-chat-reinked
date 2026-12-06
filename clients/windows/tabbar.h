#ifndef __TABBAR_H__
#define __TABBAR_H__

/////////////////////////////////////////////////////////////////////////////
/////////////////////////////////////////////////////////////////////////////
// CTabBar window

// Have to subclass this because the default WM_GETDLGCODE handler for
// this control does not let the Tab key get through.
class CTabBarTabCtrl : public CTabCtrl
{
public:
	CTabBarTabCtrl() : m_dragTab(-1) {}
	void ShowTabMenu(int tab, CPoint ptScreen);
protected:
	int		m_dragTab;		// the tab the mouse went down on, while it may be dragged out
	CPoint	m_dragFrom;
    afx_msg UINT OnGetDlgCode();
	afx_msg void OnChar(UINT nChar, UINT nRepCnt, UINT nFlags);
	afx_msg void OnLButtonDown(UINT nFlags, CPoint point);
	afx_msg void OnLButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnMouseMove(UINT nFlags, CPoint point);
	afx_msg void OnCaptureChanged(CWnd* pWnd);
	afx_msg void OnRButtonUp(UINT nFlags, CPoint point);
	afx_msg void OnContextMenu(CWnd* pWnd, CPoint point);
	DECLARE_MESSAGE_MAP()
};

class CTabBar : public CControlBar
{
// Construction
public:
	CTabBar();

// Attributes
public:
	CTabBarTabCtrl	m_tabCtrl;
	CImageList		m_images;

	BOOL			m_bDeleteFont;
	CFont			m_font;
	LONG			m_lLargestTab;

// Operations
public:
	virtual void OnUpdateCmdUI( CFrameWnd* pTarget, BOOL bDisableIfNoHndler ) {};
	// virtual CSize CalcFixedLayout( BOOL bStretch, BOOL bHorz );
	virtual CSize CalcDynamicLayout( int nLength, DWORD dwMode );
	void AddMDITab(const char *szChanName, CChatDoc *pDoc, BOOL bSelectIt = TRUE);
	void DelMDITab(int i);
	void GetTabString(int i, CString &name);
	int FindTabNum(CChatDoc *);
	CChatDoc *GetTabDoc(int index);
	void SetTabIcon(int tabNum, int iIcon);

// Overrides
	// ClassWizard generated virtual function overrides
	//{{AFX_VIRTUAL(CTabBar)
	//}}AFX_VIRTUAL

// Implementation
public:
	virtual ~CTabBar();
	afx_msg LRESULT OnChatDpiChanged(WPARAM, LPARAM);

	// Generated message map functions
protected:
	//{{AFX_MSG(CTabBar)
	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnSize(UINT nType, int cx, int cy);
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);
	//}}AFX_MSG
	afx_msg void OnSelchangeTab(NMHDR* pNMHDR, LRESULT* pResult);
	afx_msg void OnKeyDown(NMHDR* pNMHDR, LRESULT* pResult);
	DECLARE_MESSAGE_MAP()
};

extern void SetActiveTab(CChatDoc *pDoc);

// Rooms in windows of their own. A tab dragged off the tab bar (or Move to
// New Window on its menu) becomes a window; dragging that window's title back
// onto the tab bar (or Move Back to Main Window on its window menu) makes it
// a tab again.
class CChildFrame;
BOOL DetachTab(CChatDoc *pDoc, CPoint ptScreen, BOOL bFollowMouse);
void ReattachTab(CChildFrame *pFrame, BOOL bShow);
// Every room as a menu item (ID_WINDOW_ROOM_FIRST...), for the Window menu and the
// notification area icon's menu. Returns how many.
int AppendRoomItems(CMenu* pPopup, BOOL bSeparator);
// The main window came to the front: its room is the current one again.
void NoteMainWindowActive();

// The Window menu. Rooms are always tabs (maximized in the main window) or
// windows of their own; nothing is cascaded, tiled or minimized.
void NextTab(int step);
BOOL CanTearOffCurrent();
void TearOffCurrent();
BOOL AnyTornOff();
void ReattachAll();
void FillWindowMenu(CMenu* pPopup);		// the list of rooms at its end
void ChooseWindowMenuRoom(UINT nID);
// While a tab is moved out or back, the room's frame may be restored.
BOOL TabsMoving();

#endif // __TABBAR_H__
