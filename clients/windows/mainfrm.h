// MainFrm.h : interface of the CMainFrame class
//
/////////////////////////////////////////////////////////////////////////////


#include "chatbars.h"
#include "titlebar.h"

// Posted to the main frame when a room window is maximized or activated.
constexpr UINT WM_HIDE_CHILD_MENU = WM_APP + 0x374;
// From the notification area icon.
constexpr UINT WM_TRAY_NOTIFY = WM_APP + 0x375;

// A whisper, or your name in a room, while you are elsewhere: the taskbar
// button and the notification area icon say so.
void NotifyAttention(const char* why);

class CMainFrame;

// Watches the MDI client set the frame menu, so the title bar can show it.
class CMdiMenuWatch : public CWnd
{
public:
	CMainFrame* m_pFrame = nullptr;
protected:
	virtual LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam);
};

class CMainFrame : public CMDIFrameWnd
{
	DECLARE_DYNAMIC(CMainFrame)
public:
	CMainFrame();
	virtual ~CMainFrame();


	void OleShuttingDown()
	{m_bOleShuttingDown = TRUE;}



// Attributes
public:

// Operations
public:
	virtual void GetMessageString( UINT nID, CString& rMessage ) const;
	void AutoArrangeWindows();
	void AdoptMenu();					// move the frame menu into the title bar
	HMENU MainMenu();					// the menu, wherever it is shown
	virtual void OnUpdateFrameMenu(HMENU hMenuAlt);
	virtual void OnUpdateFrameTitle(BOOL bAddToTitle);	// "Network - room"
	void RefreshStatusBar();
	void UpdateTrayIcon();				// add, change or remove the notification area icon
	void TrayAttention(const char* why);

// Overrides
	// ClassWizard generated virtual function overrides
	//{{AFX_VIRTUAL(CMainFrame)
	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);
	virtual LRESULT WindowProc( UINT message, WPARAM wParam, LPARAM lParam );
	virtual BOOL PreTranslateMessage( MSG* pMsg );
	//}}AFX_VIRTUAL

// Implementation
public:
#ifdef _DEBUG
	virtual void AssertValid() const;
	virtual void Dump(CDumpContext& dc) const;
#endif

public:  // control bar embedded members
	CStatusBar  m_wndStatusBar;
	CChatToolBar m_wndToolBar;
	CTabBar	m_wndTabBar;
	CTitleBar	m_titleBar;
	CMdiMenuWatch	m_mdiWatch;
	bool	m_bCustomFrame = false;		// our own title bar instead of the caption and menu bar
	bool	m_bAltAlone = false;
	bool	m_bNcTracking = false;
	bool	m_trayShown = false;		// the notification area icon is there
	bool	m_trayBadge = false;		// ...with a dot: something happened while you were away
	CString	m_trayWhy;
	void ShowFromTray();
	void ShowTrayMenu(CPoint ptScreen);

	static BOOL CALLBACK SendBroadcastProc(HWND hwnd, LPARAM lParam);
	void SendMessageToAllChildWindows(UINT nMsg, WPARAM wParam = 0, LPARAM lParam = 0);

// Generated message map functions
protected:
	//{{AFX_MSG(CMainFrame)
	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnInitMenuPopup(CMenu* pPopupMenu, UINT nIndex, BOOL bSysMenu);
	afx_msg void OnViewStatusBar();
    afx_msg void OnOnyxDeviceReview();
    afx_msg void OnOnyxProtectedRoom();
    afx_msg void OnOnyxRoomCall();
    afx_msg void OnUpdateOnyxRoomCall(CCmdUI*);
    afx_msg void OnUpdateOnyxDeviceReview(CCmdUI*);
	afx_msg void OnUpdateViewStatusBar(CCmdUI* pCmdUI);
	afx_msg void OnUpdateFilePrintPreview(CCmdUI* pCmdUI);
	afx_msg BOOL OnQueryNewPalette();
	afx_msg void OnPaletteChanged(CWnd* pFocusWnd);
	afx_msg void OnTimer(UINT_PTR nIDEvent);
	afx_msg BOOL OnBarCheck(UINT nID);
	afx_msg BOOL OnMDIWindowCmd(UINT nID);
	afx_msg void OnWindowTileAuto();
	afx_msg void OnUpdateWindowTileAuto(CCmdUI* pCmdUI);
	afx_msg void OnWindowNextTab();
	afx_msg void OnWindowPrevTab();
	afx_msg void OnWindowTearOff();
	afx_msg void OnUpdateWindowTearOff(CCmdUI* pCmdUI);
	afx_msg void OnWindowReattachAll();
	afx_msg void OnUpdateWindowReattachAll(CCmdUI* pCmdUI);
	afx_msg void OnWindowRoom(UINT nID);
	afx_msg void OnSize(UINT type, int cx, int cy);
	afx_msg void OnViewTrayIcon();
	afx_msg void OnUpdateViewTrayIcon(CCmdUI* pCmdUI);
	afx_msg void OnViewMinToTray();
	afx_msg void OnUpdateViewMinToTray(CCmdUI* pCmdUI);
	afx_msg void OnSysColorChange();
	afx_msg void OnMenuSelect(UINT nItemID, UINT nFlags, HMENU hSysMenu);
	//}}AFX_MSG
	afx_msg void OnClose();
	afx_msg LRESULT OnHideChildMenu(WPARAM, LPARAM);
	LRESULT CustomFrameMessage(UINT message, WPARAM wParam, LPARAM lParam, bool& handled);
//	afx_msg LRESULT OnSetMessageString(WPARAM wParam, LPARAM lParam);
	DECLARE_MESSAGE_MAP()


private:
	BOOL m_bOleShuttingDown;
	CFont m_statusFont;

};

