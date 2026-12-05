// status.cpp : implementation file
//

#include "stdafx.h"
#include "chat.h"
#include "binddoc.h"
#include "chatdoc.h"
#include "userinfo.h"
#include "textcore.h"
#include "textview.h"
#include "status.h"
#include "ui.h"
#include <string>
#include <ctime>

#define IDC_RICHEDIT	501

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

/////////////////////////////////////////////////////////////////////////////
// CStatusView

IMPLEMENT_DYNCREATE(CStatusView, CTextView)

CStatusView::CStatusView()
{
}

CStatusView::~CStatusView()
{
	cui.m_pvStatusView = NULL;   // Should no longer reference it!
}


BEGIN_MESSAGE_MAP(CStatusView, CTextView)
	//{{AFX_MSG_MAP(CStatusView)
	ON_WM_SHOWWINDOW()
	ON_WM_CREATE()
	ON_WM_CONTEXTMENU()
	ON_UPDATE_COMMAND_UI(ID_VIEW_COMICS, OnUpdateViewComics)
	ON_UPDATE_COMMAND_UI(ID_VIEW_TEXT, OnUpdateViewText)
	//}}AFX_MSG_MAP
END_MESSAGE_MAP()


/////////////////////////////////////////////////////////////////////////////
// CStatusView diagnostics

#ifdef _DEBUG
void CStatusView::AssertValid() const
{
	CTextView::AssertValid();
}

void CStatusView::Dump(CDumpContext& dc) const
{
	CTextView::Dump(dc);
}
#endif //_DEBUG

/////////////////////////////////////////////////////////////////////////////
// CStatusView message handlers


// Server lines the client has no special handling for arrive whole
// (":server 250 me :text"); the status window shows only what they say.
static std::string TidyServerLine(const char* line, size_t length, bool raw)
{
	std::string text(line, length);
	if (raw && !text.empty() && text[0] == ':') {
		// Drop the prefix and command, and for a numeric the target nick.
		size_t at = text.find(' ');
		const size_t cmdStart = at == std::string::npos ? text.size() : at + 1;
		size_t cmdEnd = text.find(' ', cmdStart);
		if (cmdEnd == std::string::npos) cmdEnd = text.size();
		const std::string command = text.substr(cmdStart, cmdEnd - cmdStart);
		const bool numeric = command.size() == 3 && isdigit((unsigned char)command[0])
			&& isdigit((unsigned char)command[1]) && isdigit((unsigned char)command[2]);
		size_t rest = cmdEnd < text.size() ? cmdEnd + 1 : text.size();
		if (numeric && rest < text.size() && text[rest] != ':') {
			const size_t next = text.find(' ', rest);
			rest = next == std::string::npos ? text.size() : next + 1;
		}
		// 329: when a room was created.
		if (command == "329") {
			char room[256] = "", when[32] = "";
			if (sscanf(text.c_str() + rest, "%255s %31[0-9]", room, when) == 2) {
				const time_t t = (time_t)_strtoui64(when, NULL, 10);
				struct tm local;
				char date[64] = "";
				if (localtime_s(&local, &t) == 0)
					strftime(date, sizeof(date), "%d %b %Y %H:%M", &local);
				return std::string(room) + " was created " + date;
			}
		}
		text.erase(0, rest);
	}
	// "word :text" reads as "word: text"; a bare ":text" as "text".
	if (!text.empty() && text[0] == ':')
		return text.substr(1);
	const size_t colon = text.find(" :");
	if (colon != std::string::npos && text.find(' ') == colon) {
		const std::string trailing = text.substr(colon + 2);
		return trailing.empty() ? text.substr(0, colon) : text.substr(0, colon) + ": " + trailing;
	}
	// "A=1 B=2 :are supported by this server" just loses the colon.
	if (colon != std::string::npos)
		text.erase(colon + 1, 1);
	return text;
}

void AddToStatus(CIrcPrint &ircPrint, const char *szLine, CDWordArray *prgdwFormatting)
{
	int i;
	static BOOL		sbNewLine = FALSE;
	CStatusView*	pStatus = (CStatusView*) GetStatusView();

	ASSERT(ircPrint.m_iType == PT_WHOLESTRING || !prgdwFormatting);

	if (pStatus)
	{
		switch (ircPrint.m_iType)
		{
		case PT_NOTINIT:
			break;
		case PT_LASTSTRING:
			if (*ircPrint.m_szMessage)
				ircPrint.m_szMessage++;
			szLine = (char *)strchr(ircPrint.m_szMessage, ':');
			if (szLine)
				szLine++;
			break;
		case PT_OFFSET:
			if (!(szLine = ircPrint.m_szMessage))
			{
				ASSERT(FALSE);
				return;
			}
			for (i = 0; i < ircPrint.m_offset; i++)
			{
				szLine = (char *)strchr(szLine, ' ');
				if (!szLine)
					return;
				else
					szLine++;	// move beyond the space
			}
			break;
		case PT_NONE:
			sbNewLine |= ircPrint.m_bNewLine;	// REGISB: won't be able to append empty lines with this solution
			return;								// but we shouldn't have to do that

			//if (!ircPrint.m_bNewLine)
			//	return;
			//ircPrint.m_bNewLine = FALSE;  // just displaying the line adds a newline
			//szLine = " "; // won't add empty message
			//break;
		case PT_WHOLESTRING:
			szLine = ircPrint.m_szMessage;
			break;
		}

		int cbLen;
		const char *szEnd = strchr(szLine, '\r');
		if (szEnd)
			cbLen = szEnd - szLine;
		else
			cbLen = strlen(szLine);
		const BOOL bGap = sbNewLine;
		sbNewLine = ircPrint.m_bNewLine;
		std::string tidy;
		if (!prgdwFormatting && (ircPrint.m_iType == PT_NOTINIT || ircPrint.m_iType == PT_OFFSET)) {
			tidy = TidyServerLine(szLine, cbLen, ircPrint.m_iType == PT_NOTINIT);
			if (tidy.empty())
				return;
			szLine = tidy.c_str();
			cbLen = (int) tidy.size();
		}
		pStatus->m_transcript.Status(szLine, cbLen,
									 prgdwFormatting ? prgdwFormatting->GetData() : NULL,
									 prgdwFormatting ? (int) prgdwFormatting->GetSize() : 0,
									 ircPrint.m_tone, bGap != FALSE);
		pStatus->GetDocument()->RegisterNewContent();
	}
}

void CStatusView::OnInitialUpdate() 
{
	// don't call textview's oninitialupdate -- don't want login dialog
	CView::OnInitialUpdate();
}


void CStatusView::OnActivateView(BOOL bActivate, CView* pActivateView, CView* pDeactiveView) 
{
	// don't call textview's onactivateview -- don't want login dialog
	CView::OnActivateView(bActivate, pActivateView, pDeactiveView);

	if (bActivate) {
		m_pRichEdit->ShowWindow(SW_NORMAL);	// fixes a bug in TextView (otherwise it can be stuck, inactive)
		GetDocument()->SetFocusToSayWnd();
	}
}

int CStatusView::OnCreate(LPCREATESTRUCT lpCreateStruct) 
{
	if (CTextView::OnCreate(lpCreateStruct) == -1)
		return -1;
	
	m_textCore.bSetInsertBlank(0);

	return 0;
}

void CStatusView::OnUpdateViewComics(CCmdUI* pCmdUI) 
{
	pCmdUI->Enable(FALSE);
	pCmdUI->SetCheck(FALSE);
}

void CStatusView::OnUpdateViewText(CCmdUI* pCmdUI) 
{
	pCmdUI->Enable(FALSE);
	pCmdUI->SetCheck(TRUE);
}


int 
CStatusView::LoadContextMenu(
CMenu& menu)
{
	menu.LoadMenu (IDR_STATUSVIEW);
	return 0;
}
