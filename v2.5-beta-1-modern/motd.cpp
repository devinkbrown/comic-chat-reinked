// motd.cpp : implementation file
//

#include "stdafx.h"
#include "uitheme.h"
#include "chat.h"
#include "motd.h"
#include "format.h"
#include "ircproto.h"
#include "mschat.h"
#include "ui.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

extern CChatApp theApp;

/////////////////////////////////////////////////////////////////////////////
// CMOTD dialog


CMOTD::CMOTD(CWnd* pParent /*=NULL*/)
	: CCSDialog(CMOTD::IDD, pParent)
{
	//{{AFX_DATA_INIT(CMOTD)
	m_bShowMOTD = FALSE;
	//}}AFX_DATA_INIT
}


void CMOTD::DoDataExchange(CDataExchange* pDX)
{
	CCSDialog::DoDataExchange(pDX);
	//{{AFX_DATA_MAP(CMOTD)
	DDX_Check(pDX, IDC_SHOW_MOTD, m_bShowMOTD);
	//}}AFX_DATA_MAP
}


BEGIN_MESSAGE_MAP(CMOTD, CCSDialog)
	//{{AFX_MSG_MAP(CMOTD)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// CMOTD message handlers

void SetFlag(DWORD &dw, DWORD dwMask, BOOL bValue)
{
	if (bValue)
		dw |= dwMask;
	else
		dw &= ~dwMask;
}

namespace {
CMOTD *g_pMOTD = NULL;		// the open message of the day, if any
}

// Shows the message of the day in its own window, which does not take the
// focus from the chat or stop it while it is open.
void ShowMOTD(const char *szLUsers, const char *szMOTD)
{
	if (g_pMOTD && ::IsWindow(g_pMOTD->m_hWnd))
		g_pMOTD->DestroyWindow();
	CMOTD *dlg = new CMOTD(AfxGetMainWnd());
	dlg->m_strLUSER = szLUsers;
	dlg->m_strMOTD = szMOTD;
	dlg->m_bShowMOTD = ISTRUE(theApp.m_flags1 & F1_SHOWMOTD);
	if (!dlg->Create(CMOTD::IDD, AfxGetMainWnd()))
	{
		delete dlg;
		return;
	}
	g_pMOTD = dlg;
	dlg->ShowWindow(SW_SHOWNOACTIVATE);
}

void CMOTD::OnOK()
{
	UpdateData(TRUE);
	SetFlag(theApp.m_flags1, F1_SHOWMOTD, m_bShowMOTD);
	DestroyWindow();
}

void CMOTD::OnCancel()
{
	UpdateData(TRUE);
	SetFlag(theApp.m_flags1, F1_SHOWMOTD, m_bShowMOTD);
	DestroyWindow();
}

void CMOTD::PostNcDestroy()
{
	if (g_pMOTD == this)
		g_pMOTD = NULL;
	delete this;
}

void CMOTD::PutServerText(const CString& text, COLORREF color)
{
	CHARFORMAT cf = {};
	cf.cbSize = sizeof(cf);
	cf.dwMask = CFM_COLOR;
	cf.crTextColor = color;
	m_edit.SetSelectionCharFormat(cf);
	if (text.IsEmpty())
		return;
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, text.GetLength(), NULL, 0) > 0)
	{
		SETTEXTEX set = { ST_SELECTION, CP_UTF8 };
		m_edit.SendMessage(EM_SETTEXTEX, (WPARAM) &set, (LPARAM) (const char *) text);
	}
	else
		m_edit.ReplaceSel(text);
}


BOOL CMOTD::OnInitDialog() 
{
	CCSDialog::OnInitDialog();
	
	RECT editDims;
	GetDlgItem(IDC_EDITPOS)->GetWindowRect(&editDims);
	ScreenToClient(&editDims);
	VERIFY(m_edit.Create(WS_TABSTOP | WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER | ES_READONLY, editDims, this, 5 ));
	// Server banners are often drawn in characters: keep them in columns.
	CHARFORMAT cf = {};
	cf.cbSize = sizeof(cf);
	cf.dwMask = CFM_FACE | CFM_SIZE | CFM_CHARSET;
	lstrcpynA(cf.szFaceName, "Consolas", LF_FACESIZE);
	cf.yHeight = 180;
	cf.bCharSet = DEFAULT_CHARSET;
	m_edit.SetDefaultCharFormat(cf);
	m_edit.SetBackgroundColor(FALSE, ui::Window());
	PutServerText(m_strLUSER, ui::ToneColor(ui::Tone::Info));
	if (!m_strLUSER.IsEmpty()) m_edit.ReplaceSel("\n");
	PutServerText(m_strMOTD, ui::WindowText());
	m_edit.SetSel (0, 0);
	return FALSE;  // the chat keeps the focus
}


const DWORD CMOTD::m_nHelpIDs[] =
{
	IDC_EDITPOS,			IDH_VIEW_MESSAGEOFDAY,
	IDC_SHOW_MOTD,			IDH_VIEW_MSGOFDAY_ONCONNECT,
	0, 0
};


/////////////////////////////////////////////////////////////////////////////
// CAwayDlg dialog

CAwayDlg::CAwayDlg(CWnd* pParent /*=NULL*/)
	: CDialog(CAwayDlg::IDD, pParent)
{
	//{{AFX_DATA_INIT(CAwayDlg)
	//}}AFX_DATA_INIT
}


void CAwayDlg::DoDataExchange(CDataExchange* pDX)
{
	CDialog::DoDataExchange(pDX);
	//{{AFX_DATA_MAP(CAwayDlg)
	DDX_Control(pDX, IDC_AWAYMSG, m_rtfAwayMsg);
	//}}AFX_DATA_MAP
}


BEGIN_MESSAGE_MAP(CAwayDlg, CDialog)
	//{{AFX_MSG_MAP(CAwayDlg)
	ON_NOTIFY(EN_SELCHANGE, IDC_AWAYMSG, OnChangeAwayMsg)
	ON_NOTIFY(EN_MSGFILTER, IDC_AWAYMSG, OnFilterAwayMsg)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// CAwayDlg message handlers

void CAwayDlg::OnChangeAwayMsg(NMHDR *pNotifyStruct, LRESULT *plResult)
{
	CString strMesg;
	CWnd *msgWin = GetDlgItem(IDC_AWAYMSG);
	msgWin->GetWindowText(strMesg);
	strMesg.TrimLeft();
	GetDlgItem(IDOK)->EnableWindow(!strMesg.IsEmpty());

	*plResult = 0L;
}


void CAwayDlg::OnFilterAwayMsg(NMHDR *pNotifyStruct, LRESULT *plResult)
{
	MSGFILTER*	pMSGFILTER = (MSGFILTER*) pNotifyStruct;

	ASSERT(pNotifyStruct);

	if((pNotifyStruct->code == EN_MSGFILTER) && (pMSGFILTER->msg == WM_RBUTTONDOWN))
		m_rtfAwayMsg.ShowFormattingPopUp(LOWORD(pMSGFILTER->lParam), HIWORD(pMSGFILTER->lParam));

	*plResult = 0L;
}


BOOL CAwayDlg::OnInitDialog() 
{
	CDialog::OnInitDialog();

	m_rtfAwayMsg.UseDefaultCharFormat();
	m_rtfAwayMsg.bSetTextColor(m_rtfAwayMsg.m_crTextColor);
	m_rtfAwayMsg.LimitText(MAX_INPUTLEN);
	m_rtfAwayMsg.bSetWindowFormattedText(m_rtfAwayMsg.m_strText, m_rtfAwayMsg.m_prgdwFormatting);

	// Need to add the EN_SELCHANGE notification to the dwEventMask of the rich text control
	DWORD dwEventMask = (DWORD) m_rtfAwayMsg.GetEventMask();
	m_rtfAwayMsg.SetEventMask(dwEventMask | ENM_SELCHANGE | ENM_MOUSEEVENTS);

	return TRUE;
}

void CAwayDlg::OnOK()
{
	if (m_rtfAwayMsg.m_pFont)
	{
		if (m_rtfAwayMsg.m_prgdwFormatting)
		{
			m_rtfAwayMsg.m_prgdwFormatting->RemoveAll();
			delete m_rtfAwayMsg.m_prgdwFormatting;
		}
		m_rtfAwayMsg.m_prgdwFormatting = PRGDWGetFormatting(&m_rtfAwayMsg, m_rtfAwayMsg.m_pFont, m_rtfAwayMsg.m_crTextColor);
	}

	m_rtfAwayMsg.GetWindowText(m_rtfAwayMsg.m_strText); 

	CDialog::OnOK();
}

