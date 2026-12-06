// ChildFrm.h : interface of the CChildFrame class
//
/////////////////////////////////////////////////////////////////////////////

class CChildFrame : public CMDIChildWnd
{
	DECLARE_DYNCREATE(CChildFrame)
public:
	CChildFrame();
	virtual ~CChildFrame();

// Attributes
public:
	BOOL m_bPositioned;
	// A room dragged out of the main window lives in a window of its own;
	// this is that window, and how the room looked as a tab, to go back.
	HWND m_hwndTearOff;
	DWORD m_dwMdiStyle, m_dwMdiExStyle;

// Operations
public:
	virtual void GetMessageString( UINT nID, CString& rMessage ) const;
	void UpdateMDITab(UINT flags);
	// Makes this the room commands and the status bar apply to, as
	// switching to its tab does.
	void NoteActive();
	virtual BOOL DestroyWindow();
	virtual BOOL PreTranslateMessage(MSG* pMsg);

// Overrides
	// ClassWizard generated virtual function overrides
	//{{AFX_VIRTUAL(CChildFrame)
	public:
	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);
	virtual void ActivateFrame(int nCmdShow = -1);
	//}}AFX_VIRTUAL
	virtual void OnUpdateFrameMenu(BOOL bActive, CWnd* pActivateWnd,
		HMENU hMenuAlt);

// Implementation
public:

#ifdef _DEBUG
	virtual void AssertValid() const;
	virtual void Dump(CDumpContext& dc) const;
#endif

// Generated message map functions
protected:
	//{{AFX_MSG(CChildFrame)
	afx_msg void OnMDIActivate(BOOL bActivate, CWnd* pActivateWnd, CWnd* pDeactivateWnd);
	afx_msg void OnClose();
	afx_msg void OnSysCommand(UINT nID, LPARAM lParam);
	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnDestroy();
	//}}AFX_MSG
	afx_msg void OnWindowPosChanging( WINDOWPOS* lpwndpos );
	afx_msg void OnWindowPosChanged( WINDOWPOS* lpwndpos );
	DECLARE_MESSAGE_MAP()
};

/////////////////////////////////////////////////////////////////////////////
