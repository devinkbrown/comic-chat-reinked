// filesend.h : header file
//

/////////////////////////////////////////////////////////////////////////////

// CFileProgress dialog

struct FILETXINFO;

class CFileProgress : public CDialog
{
// Construction
public:
	CFileProgress(CWnd* pParent = NULL);   // standard constructor
	~CFileProgress();

// Dialog Data
	//{{AFX_DATA(CFileProgress)
	enum { IDD = IDD_FILE_TRANSFER };
	CProgressCtrl	m_fileProgress;
	CString	m_bytesSent;
	CString	m_bytesTotal;
	CString	m_strStatus;
	CString	m_strXferredLabel;
	//}}AFX_DATA
	CString m_strFileName;
	CString m_strOtherGuy;
	BOOL m_bSending;
	FILETXINFO *m_fileTX;


// Overrides
	// ClassWizard generated virtual function overrides
	//{{AFX_VIRTUAL(CFileProgress)
	protected:
	virtual void DoDataExchange(CDataExchange* pDX);    // DDX/DDV support
	//}}AFX_VIRTUAL

// Implementation
protected:

	// Generated message map functions
	//{{AFX_MSG(CFileProgress)
	virtual void OnCancel();
	virtual BOOL OnInitDialog();
	//}}AFX_MSG
	DECLARE_MESSAGE_MAP()
	afx_msg LRESULT OnStatChange(WPARAM wParam, LPARAM lParam);
};

struct FILETXINFO {
	HWND progHwnd;
	CFileProgress *progDlg;
	unsigned long hostAddr;		// only set on receive
	unsigned short port;
	volatile LONG workerActive;
	char pathName[MAX_PATH];
	LONGLONG fileSize;		// -1 for an offer with no size
	alignas(8) volatile LONG64 bytesTransferred;
	volatile LONG bCancel;
	BOOL replaceExisting;
	BOOL timedOut;
	HANDLE hFile;
};

namespace dcc {
	bool offeredSize(HANDLE file, LONGLONG& size);
	bool parseSize(const char* text, LONGLONG& size);
	CString sendOffer(const char* quotedFile, DWORD host, unsigned short port, LONGLONG size);
	bool acknowledge(DWORD wireCount, LONGLONG sent, LONGLONG& confirmed);
}
