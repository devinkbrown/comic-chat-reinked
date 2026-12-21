//=--------------------------------------------------------------------------=
// IrcSock.Cpp:		Implementation of CIrcSocket C++ class
//=--------------------------------------------------------------------------=
// Copyright  1998  Microsoft Corporation.  All Rights Reserved.
//=--------------------------------------------------------------------------=

// Created by RegisB on 02/19/98

#include "../portable/floodguard.h"
#include <deque>
#include "stdafx.h"
#include "../portable/ircv3.h"
#include <atlenc.h>
#include <stdexcept>
// RtlGenRandom: the system's secure random generator, for SCRAM nonces.
extern "C" BOOLEAN NTAPI SystemFunction036(PVOID buffer, ULONG length);
#pragma comment(lib, "advapi32.lib")
#include "chatprot.h"
#include "mfcscript.h"
#include "chat.h"
#include "chatdoc.h"
#include "ircsock.h"
#include "ircproto.h"
#include "histent.h"
#include "setupdlg.h"
#include "ui.h"
#include "ccommon.h"
#include "format.h"
#include "status.h"
#include "motd.h"
#include "avatar.h"
#include "conn.h"
#include "onyxcall.h"
#include <ws2tcpip.h>


extern CChatApp theApp;

static CString		g_strBan;
static CStringArray g_arrayBans;

#define SET_CMD(sz)		sz, (sizeof(sz) - 1)
//
// This table contains all supported IRC commands. MUST BE SORTED
// and MUST match the order of ID_CMD in ircsock.h
//
PRIRCCMD g_rgIrcCmd[]=
{
	SET_CMD("ACCESS"),	0x03, 0x00,
	SET_CMD("ACTION"),	0x02, 0x00,
	SET_CMD("AUTH"),	0x03, 0x00,
	SET_CMD("AWAY"),	0x02, 0x00,
	SET_CMD("CLONE"),	0x03, 0x00,
	SET_CMD("CREATE"),	0x02, 0x00,
	SET_CMD("DATA"),	0x02, 0x00,
	SET_CMD("ERROR"),	0x02, 0x00,
	SET_CMD("INFO"),	0x03, 0x00,
	SET_CMD("INVITE"),	0x02, 0x02,
	SET_CMD("ISON"),	0x03, 0x01,
	SET_CMD("JOIN"),	0x02, 0x00,
	SET_CMD("KICK"),	0x02, 0x02,
	SET_CMD("KILL"),	0x02, 0x01,
	SET_CMD("KILLED"),	0x02, 0x00,
	SET_CMD("KLINE"),	0x03, 0x00,
	SET_CMD("KNOCK"),	0x03, 0x00,
	SET_CMD("LIST"),	0x02, 0x00,
	SET_CMD("LISTX"),	0x03, 0x00,
	SET_CMD("LUSERS"),	0x03, 0x00,
	SET_CMD("ME"),		0x02, 0x00,
	SET_CMD("MODE"),	0x02, 0x01,
	SET_CMD("MSG"),		0x02, 0x00,
	SET_CMD("NAMES"),	0x03, 0x00,
	SET_CMD("NICK"),	0x02, 0x01,
	SET_CMD("NOTICE"),	0x02, 0x00,
	SET_CMD("PART"),	0x02, 0x00,
	SET_CMD("PASS"),	0x02, 0x00,
	SET_CMD("PING"),	0x03, 0x00,
	SET_CMD("PONG"),	0x02, 0x00,
	SET_CMD("PRIVMSG"),	0x02, 0x00,
	SET_CMD("PROP"),	0x02, 0x00,
	SET_CMD("QUIT"),	0x02, 0x00,
	SET_CMD("QUOTE"),	0x03, 0x00,
	SET_CMD("RAW"),		0x03, 0x00,
	SET_CMD("REPLY"),	0x02, 0x00,
	SET_CMD("REQUEST"),	0x02, 0x00,
	SET_CMD("SERVER"),	0x01, 0x00,
	SET_CMD("SOUND"),	0x02, 0x00,
	SET_CMD("THINK"),	0x02, 0x00,
	SET_CMD("TOPIC"),	0x03, 0x01,
	SET_CMD("UNKLINE"),	0x03, 0x00,
	SET_CMD("USER"),	0x03, 0x00,
	SET_CMD("USERHOST"),0x03, 0x01,
	SET_CMD("WHISPER"),	0x02, 0x00,
	SET_CMD("WHO"),		0x02, 0x00,
	SET_CMD("WHOIS"),	0x03, 0x01
};

extern void ChatChangeMemberPrefix(CChatDoc *doc, const char *szNickname, char mode, BOOL add);
extern void IgnoreUser(const char *, const char *, BOOL, BOOL);
extern void ShowIdentity(const char *nick, const char *user, const char *host);


SHORT NGetCmd(CHAR* szCmd)
{
	ASSERT(szCmd);
	//
	// binary search the command table
	//
	SHORT	nMiddle;
	SHORT	nStart, nEnd;	// search range
	SHORT	nRet;
	
	nStart	= 0;
	nEnd	= cmdidMax - 1;

	do
	{
		nMiddle = (nEnd - nStart)/2 + nStart;

		nRet = ::lstrcmpi(szCmd, g_rgIrcCmd[nMiddle].szCmd);
		if (0 == nRet) // a match
			return nMiddle;
		
		if (nStart == nEnd)
			break;

		if (-1 == nRet)
		{
			//
			// The cmd is less than
			//
			nEnd = nMiddle;
		}
		else
		{
			if (nMiddle != nStart)
				nStart = nMiddle;
			else
				nStart = nEnd;
		}
	}
	while (TRUE);
		
	return -1;	// not found
}


void ParseIt(const char *szMessage, PIRCPARSE pParse, BOOL bDoubleQuotes /*=FALSE*/)
{
	// parse prefix
	const char	*szStart = szMessage;
	char		*szBody, *szCurToken;
	char		szPrefixBuff[300];

	pParse->nick[0] = '\0';
	pParse->user[0] = '\0';
	pParse->machine[0] = '\0';
	pParse->lastString = NULL;
	pParse->uCode = 0;
	pParse->nArgs = 0;
	ZeroMemory(pParse->args, sizeof(CHAR*) * MAXARGS);
	ZeroMemory(pParse->nOffsets, sizeof(SHORT) * MAXARGS);

	if (*szMessage == ':')
	{	// there's a prefix
		szMessage++;					// don't include the colon
		pParse->bHasPrefix = TRUE;
		szBody = (char *)strchr(szMessage, ' ');
		// A malformed/truncated server line can contain a prefix without a
		// command. ASSERT alone is not sufficient here: release builds compile
		// it out, leaving pointer arithmetic and later dereferences on NULL.
		if (!szBody)
			return;
		int cbPrefixSize = szBody - szMessage;
		cbPrefixSize = min(cbPrefixSize, sizeof(szPrefixBuff)-1);
		strncpy(szPrefixBuff, szMessage, cbPrefixSize);
		szPrefixBuff[cbPrefixSize] = '\0';
		char *szStart = szPrefixBuff;
		char *szEnd = NULL;
		if (!CHANNELPREFIX(*szStart)) szEnd = strpbrk(szStart, "!@");	// parse snick (must be present)
		if (szEnd)
		{
			int nChars = szEnd - szStart;
			nChars = min(nChars, sizeof(pParse->nick)-1);
			strncpy(pParse->nick, szStart, nChars);
			pParse->nick[nChars] = '\0';
			if (*szEnd == '!')
			{	// parse user
				szStart = szEnd+1;
				szEnd = (char *)strchr(szStart, '@');
				if (szEnd)
				{
					int nChars = szEnd - szStart;
					nChars = min(nChars, sizeof(pParse->user)-1);
					strncpy(pParse->user, szStart, nChars);
					pParse->user[nChars] = '\0';
					nChars = sizeof(pParse->machine)-1;
					strncpy(pParse->machine, szEnd+1, nChars);			// nfield now pts to !, parse machine
					pParse->machine[nChars] = '\0';
				}
			}
		}
		else
			if (strlen(szPrefixBuff) < sizeof(pParse->nick))
				strcpy(pParse->nick, szPrefixBuff);
	}
	else
	{
		pParse->bHasPrefix = FALSE;
		szBody = UnConst(szMessage);
	}

	while (TRUE)
	{
		while (my_isspace(*szBody))
			szBody++;
		if (*szBody == ':')
		{
			szBody++;
end:		char *szEnd = strpbrk(szBody, "\r\n");
			if (!szEnd)
				szEnd = (char *)strchr(szBody, '\0');
			int cbLen = szEnd - szBody;
			if (pParse->lastString = (char*) malloc(cbLen+1))
			{
				strncpy(pParse->lastString, szBody, cbLen);
				pParse->lastString[cbLen] = '\0';
			}
			break;
		}
		char *szToken;
		if (bDoubleQuotes && *szBody == '\"')
		{
			szToken = GetToken1(szBody, &szBody, "\"\r\n", &szCurToken, FALSE /*bSkipInitialSeps*/);
			if (*szBody == '\"')	// skip the terminating double quote
			{
				szBody++;
				strcat(szToken, "\"");
			}
		}
		else
		{
			szToken = GetToken(szBody, &szBody, " \r\n", &szCurToken);
			if (!szToken)
				break;
		}
		pParse->nOffsets[pParse->nArgs] = szCurToken - szStart;
		pParse->args[pParse->nArgs++] = strdup(szToken);
		if (pParse->nArgs == MAXARGS)
		{
			TRACE("Too many parameters - Have to use lastString for remaining message.\n");
			goto end;
		}
	}

	// Now fill in uCode member
	if (pParse->args[0])
	{
		CHAR	ch = pParse->args[0][0];
		INT		i  = 0;
 		if (isdigit(ch))
		{
			// Result or Error Code
			do
			{
				pParse->uCode *= 10;
				pParse->uCode += (ch - '0');
				ch = pParse->args[0][++i];
			}
			while (isdigit(ch));
		}
	}
}


void FreeParse(PIRCPARSE pParse)
{
	if (pParse->lastString)
		free(pParse->lastString);
	for (SHORT i = 0; i < pParse->nArgs; i++)
		free(pParse->args[i]);
}


BOOL bSingleJoin(char *szAttedNick, void *pDoc, DWORD dwData)
{
	ASSERT(pDoc);
	CUserInfo* pui;
	AddAndExecute(new JoinEntry(pui = new CUserInfo(szAttedNick)), (CDocument *) pDoc);
	return pui == ((CChatDoc*) pDoc)->m_puiSelf;
}


void CSInString(char **pszString, const char *szChannelName = NULL, CChatDoc *doc = NULL) {
	ASSERT(*pszString);
	int iEncoding = (szChannelName && *szChannelName == '%') ? ENC_UTF8 : ENC_DBCS;
	if (doc && (doc->m_proto->m_dwModes & CM_MIC)) iEncoding = ENC_DBCS; // until MIC disappears
	if (!**pszString || (theApp.m_charSet == ANSI_CHARSET && iEncoding == ENC_DBCS)) return;
	char *szNewString = strdup(DecodeString(*pszString, iEncoding));
	free(*pszString);
	*pszString = szNewString;
}


void CSInPlace(char *szNick) {
	if (theApp.m_charSet == ANSI_CHARSET || *szNick == '\0') return;;
	char *szOldNick = strdup(szNick);
	CSInString(&szOldNick);
	strcpy(szNick, szOldNick);
	free(szOldNick);
}


// The changes of a MODE (flags at parameter 1) or 324 (flags at parameter 2),
// read from the whole line: the classic parser keeps only ten parameters.
static std::vector<ircv3::ModeChange> ModeChanges(const ircv3::ServerSyntax& syntax, const char *szLine, size_t flagsAt)
{
	const auto message = szLine ? ircv3::parse(szLine) : std::nullopt;
	if (!message || message->parameters.size() <= flagsAt) return {};
	const auto& p = message->parameters;
	return syntax.parse(p[flagsAt], std::vector<std::string>(p.begin() + flagsAt + 1, p.end()));
}

void ParseChannelMode(CChatDoc *doc, const ircv3::ServerSyntax& syntax, const std::vector<ircv3::ModeChange>& changes, CRoomInfo *pEnterRoom)
{
	ASSERT(doc);

	DWORD	addFlags = 0, subFlags = 0;

	for (const auto& change : changes)
	{
		const BOOL	bAdd = change.add;
		DWORD		dwDelta = 0;
		const char	*szArg2 = change.argument.c_str();
		char		mode = change.mode;
		// Member statuses keep their own letter, for the member list icons;
		// the owner, host and voice flags follow the highest one held.
		if (syntax.is_prefix_mode(mode))
		{
			ChatChangeMemberPrefix(doc, szArg2, mode, bAdd);
			continue;
		}
		// Where q, o or v is not a member status, such as a quiet list, skip it.
		if (mode == 'q' || mode == 'o' || mode == 'v')
			continue;
		switch (mode)
		{
		case 'p':
			dwDelta |= CM_PRIVATE;
			break;
		case 's':
			dwDelta |= CM_HIDDEN;
			break;
		case 'i':
			dwDelta |= CM_INVITEONLY;
			break;
		case 't':
			dwDelta |= CM_TOPICHOST;
			break;
		case 'n':
			dwDelta |= CM_NOEXTERN;
			break;
		case 'm':
			dwDelta |= CM_MODERATED;
			break;
		case 'l':
			dwDelta |= CM_USERLIMIT;
			doc->m_proto->m_dwMaxUsers = bAdd ? atoi(szArg2) : 0;
			break;
		case 'k':
			dwDelta |= CM_CHANNELKEY;
			if (bAdd)
				doc->m_proto->m_strPassword = szArg2;
			else
				doc->m_proto->m_strPassword = ""; // clear it out, since we check for changes in the value before setting
			break;
		case 'f':
			if (GetIrcProto()->IsIRCX())
			{   // +f means something else for non-IRCX servers
				dwDelta |= CM_NOFORMAT;
				if (bAdd)
				{
					theApp.m_bSaveViewMode = FALSE;
					doc->OnViewText();
				}
			}
			break;
		case 'y':
			dwDelta |= CM_MIC;
			if (bAdd && pEnterRoom)
				FixMICChannelName(doc, pEnterRoom);
			break;
		}
		if (bAdd)
			addFlags |= dwDelta;
		else
			subFlags |= dwDelta;
	}

	doc->m_proto->m_dwModes |= addFlags;
	doc->m_proto->m_dwModes &= ~subFlags;

	void UpdateSpectators(CChatDoc *doc, BOOL moderated);
	if ((addFlags | subFlags) & CM_MODERATED)
	{
		UpdateSpectators(doc, doc->m_proto->m_dwModes & CM_MODERATED);
		// REGISB 05/04/98 - Bug 2459 - code ready to be checked in if we decide to 
		// send a # Appears as when channel becomes non-moderated.
		// if (subFlags & CM_MODERATED)
		// 	doc->m_proto->ChatAnnounceNewAvatar(GetMyCharacter(), MyAvatarURL());  // announce avatar to room when the moderated flag goes away
	}
}


void GetBanString(const char *szUserName, const char *szHostName, CString& strBan) {
	ASSERT(szUserName);
	ASSERT(szHostName);
	if (!GetIrcProto()->IsIRCX() || *szUserName == '~')
		strBan.Format("*!*@%s", szHostName);  // not authenticated
	else
		strBan.Format("*!%s@%s", szUserName, szHostName);
}


// Keep credentials out of the formatting buffer shared with the UI.
static BOOL QueueCredentialLine(CIrcSocket& socket, CStringA& command) {
    const int length = command.GetLength();
    char* bytes = command.GetBuffer();
    const BOOL accepted = socket.QueueLine(bytes);
    SecureZeroMemory(bytes, length);
    command.ReleaseBuffer(0);
    return accepted;
}

static void FreePassword(char*& password) {
    if (password) {
        SecureZeroMemory(password, strlen(password));
        free(password);
        password = NULL;
    }
}

struct CIrcSocket::FloodState {
    comic_flood::Guard guard;
    std::deque<std::string> waiting;
};
comic_flood::Guard& CIrcSocket::Flood() { return m_floodState->guard; }

CIrcSocket::CIrcSocket(void) : m_floodState(std::make_unique<FloodState>()),
    m_roomPolicies(std::make_unique<ircv3::ClassicRoomPolicies>()),
    m_capabilities(std::make_unique<ircv3::Capabilities>()), m_syntax(std::make_unique<ircv3::ServerSyntax>())
{
    // Initialize SSPI related attributes
	m_pFuncTbl		= NULL;
	m_hSecLib		= NULL;
	m_bCredential	= FALSE;
	m_bContext		= FALSE;

	m_pszUserName 	= NULL;
	m_pszPassword 	= NULL;

	m_szInput		= NULL;
	m_szOutput2		= NULL;
	m_szMessage		= NULL;
	m_nAuthenticationType = authtypeNone;	// No authentication by default
	Reset();
}


CIrcSocket::~CIrcSocket(void)
{
    ResetDeviceReview();

	if (m_szInput)
		delete [] m_szInput;

	if (m_szOutput2)
		delete [] m_szOutput2;

	if (m_szMessage)
		delete [] m_szMessage;

	// Release security packages in arrays
	m_rgszSvrSecuPack.RemoveAll();
	m_rgszUsrSecuPack.RemoveAll();

    // Release the SSPI resources if allocated.
	CloseSSPI();

	EndAccountTimer();
	if (m_hSecLib)
		FreeLibrary(m_hSecLib);	// REGISB: UmeshM puts in Chatsock that this call produces a GPF on Win95

	free (m_pszUserName);
	FreePassword(m_pszPassword);
}


void CIrcSocket::CloseSSPI(void)
{
    // Release the SSPI resources if allocated.
    if (m_pFuncTbl)
	{
		if (m_bContext)
			(*(m_pFuncTbl->DeleteSecurityContext))(&m_hContext);
        if (m_bCredential)
		    (*(m_pFuncTbl->FreeCredentialHandle))(&m_hCredential);
	}
	m_bContext = FALSE;
	m_bCredential = FALSE;
}


void CIrcSocket::Reset(void)
{
    m_network.Empty();
    m_floodState->waiting.clear();
    m_floodState->guard.reset();
    if (CWnd* wnd = TimerWindow()) wnd->KillTimer(ID_FLOOD_PACE);
    m_extendedRoomFrame.clear();
    ResetDeviceReview();
    EndAccountTimer();
    m_accountServer.clear();
    m_confirmedAccount.clear();
    m_accountNick.clear();
    m_accountRegistered = m_accountFailed = false;
    *m_capabilities = {};
    *m_syntax = {};
    if (CChatServer::UsesSasl(m_nAuthenticationType)) FreePassword(m_pszPassword);
    ResetTransport();
    m_roomPolicies->reset();
    ResetModern();
	m_nSecuPackIndex= -1;
	m_bIrcXServer	= FALSE;
	m_bRegistered	= FALSE;
	m_bAnonAllowed	= FALSE;
	m_bAuthFailed	= FALSE;
	m_bJustSentModeIsIrcX = FALSE;
	m_rgszSvrSecuPack.RemoveAll();
	if (m_szInput)
		*m_szInput = '\0';
}


HRESULT CIrcSocket::HrInitAlloc(SHORT nMaxIOBuff)
{
	if (m_szInput)
	{
		delete [] m_szInput;
		m_szInput = NULL;
	}

	if (m_szOutput2)
	{
		delete [] m_szOutput2;
		m_szOutput2 = NULL;
	}

	if (m_szMessage)
	{
		delete [] m_szMessage;
		m_szMessage = NULL;
	}

	m_szInput   = new CHAR[nMaxIOBuff+1];
	m_szOutput2 = new CHAR[nMaxIOBuff+1];
	m_szMessage = new CHAR[nMaxIOBuff+1];

	if (m_szInput && m_szOutput2 && m_szMessage && cui.bAllocOutBuff((MAX_FORMATTINGPERBYTE+1)*MAX_INPUTLEN+MAX_COMMAND))
	{
		*m_szInput = *m_szOutput2 = *m_szMessage = g_chEOS;

		m_nMaxMsgLength	= nMaxIOBuff;
		return NOERROR;
	}
	else
	{
		m_nMaxMsgLength	= 0;
		return E_OUTOFMEMORY;
	}
}

BOOL 
CIrcSocket::PromptForPassword(
LPCSTR pszUserName,
BOOL bSaveInSettings)
{
	CChatServerGroup* pGroup = CurrentConnector().GetConnectingServerGroup ();
	CChatServer* pServer = CurrentConnector().GetConnectingServer ();
	BOOL bRememberPassword = pServer != NULL ? pServer->m_bRememberPassword : FALSE;
	CChatPasswordDialog dlg (GetMyPhysicalServer (), pszUserName, bRememberPassword);
	dlg.m_accountAuth = CChatServer::UsesServices(m_nAuthenticationType) ? m_nAuthenticationType : 0;
	if (theApp.DoModalDlg (&dlg) == IDOK)
	{
		FreePassword(m_pszPassword);
		m_pszPassword = strdup (dlg.m_strPassword);
		if (bSaveInSettings && pServer != NULL && pGroup != NULL)
		{
			FreePassword(pServer->m_pszPassword);
			pServer->m_pszPassword = strdup (m_pszPassword);
			pServer->m_bRememberPassword = dlg.m_bRememberPassword;
			if (!CChatServer::TakesPassword(pServer->m_nAuthenticationType))
				pServer->m_nAuthenticationType = authtypePlainText;
			HKEY hkeyGroup = CChatServiceList::GetRegistryKey (CHATSVC_HKEY_SRVGROUP, pGroup->m_pszName);
			if (hkeyGroup)
			{
				pServer->WriteToRegistry (hkeyGroup);
				CChatServiceList::ReleaseRegistryKey (hkeyGroup);
			}
		}
		return TRUE;
	}
	else
	{
		return FALSE;
	}
}


HRESULT CIrcSocket::HrModeIsIrcXFailure()
{
	HRESULT hr = NOERROR;

	if (m_bJustSentModeIsIrcX)
	{
		POSITION	pos;
		CCQuery*	pQuery = m_queries.FindQuery(ctModeIsIrcX, &pos);

		if (pQuery)
		{
			ASSERT(pos);
			m_queries.FreeRemoveAt(pos);
		}

		// Don't want to expose this error to the user, it comes from the MODE ISIRCX\r\n command on an IRC server
		ASSERT(m_bIrcXServer == FALSE);
		// Login Time, on IRC Server, anonymously
		hr = HrIrcLogin(FALSE, (CHAR*) GetMyName(), m_pszUserName, (CHAR*) GetMyRealName(), m_pszPassword);
		ASSERT(SUCCEEDED(hr) || hr==E_INVALIDARG || hr==E_FAIL);
		m_bJustSentModeIsIrcX = FALSE;
		ConnectionTimerWindow()->KillTimer(ID_ISIRCXTIMEOUT);
	}
	return hr;
}


//
//	CHAR	*szNickname			IN *your nickname. Required.
//	CHAR	*szUserName			IN *user name to use. Required.
//	CHAR	*szRealName			IN *real name to use (description). Not Required.
//	CHAR	*szPassword			IN *password. Not Required.
//								On authenticated login, you will be prompted by the security
//								dll if szUserName or szPassword are NULL
//
HRESULT 
CIrcSocket::HrIrcLogin(
BOOL bIRCX, 
CHAR *szNickname, 
CHAR *szUserName, 
CHAR *szRealName, 
CHAR *szPassword, 
BOOL bPromptForPassword)
{
	if (CChatServer::UsesSasl(m_nAuthenticationType)) return E_ACCESSDENIED;
	ASSERT(szNickname);

	if (szUserName == NULL)
	{
		szUserName = (CHAR *)GetMyUserName ();
	}

    // Saved profiles can contain longer names than the old dialog accepted.
    // Keep complete DBCS characters and preserve the historical space removal.
    auto badProfile=[this] {
        if (m_hSocket!=INVALID_SOCKET) FailWrite(WSAEINVAL);
        return E_INVALIDARG;
    };
    if (!szNickname || !*szNickname || strpbrk(szNickname," \r\n") ||
        strlen(szNickname)+7 > size_t(m_nMaxMsgLength)) return badProfile();
    char szUser[64]{};
    size_t written=0;
    const char* source=(szUserName && *szUserName) ? szUserName : szNickname;
    while (*source) {
        if (*source==' ') {++source;continue;}
        const bool pair=IsDBCSLeadByte(static_cast<BYTE>(*source))!=FALSE;
        const size_t length=pair?2:1;
        if (written+length>=sizeof(szUser) || (pair && !source[1]) ||
            *source=='\r' || *source=='\n' || (pair && (source[1]=='\r' || source[1]=='\n'))) return badProfile();
        memcpy(szUser+written,source,length);
        source+=length;written+=length;
    }
    CStringA userCommand;
    if (!m_bRegistered) {
        if (!written || (szRealName && strpbrk(szRealName,"\r\n"))) return badProfile();
        char machine[128]{};
        if (gethostname(machine,sizeof(machine)-1)==SOCKET_ERROR) strcpy(machine,g_szNoMachine);
        userCommand.Format("USER %s %s . :%s\r\n",szUser,machine,szRealName ? szRealName : "");
        if (userCommand.GetLength()>m_nMaxMsgLength) return badProfile();
    }

	if ((szPassword == NULL || *szPassword == '\0') && bPromptForPassword && 
			m_nAuthenticationType != authtypeNone)
	{
		PromptForPassword (szUser, TRUE);
		szPassword = m_pszPassword;
	}

	// need to add EncodeString calls...

	// Send the PASS and NICK command, then construct the USER command.
	// A services password goes to the services after the welcome instead.
	if (szPassword && *szPassword && !CChatServer::UsesServices(m_nAuthenticationType))
	{
		CStringA command;
        command.Format("PASS %s\r\n", szPassword);
        if (!QueueCredentialLine(*this, command)) return E_FAIL;
	}

	GetIrcProto()->ChatChangeNick(szNickname);

	if (!m_bRegistered)
	{
        if (!QueueLine(userCommand)) return E_FAIL;

		// From now on we are registered until we disconnect
		m_bRegistered = TRUE;
	}

	// If a username and password is specified, try to use it to gain operator privileges.
	if (!bIRCX && m_nAuthenticationType == authtypePlainText && 
		m_pszUserName && *m_pszUserName && m_pszPassword && *m_pszPassword)
	{
		HrIrcSetOper (m_pszUserName, m_pszPassword);
	}

	return NOERROR;
}


HRESULT CIrcSocket::HrIrcXLogin(BOOL bForceNextPackage)
{
	if (CChatServer::UsesSasl(m_nAuthenticationType)) return E_ACCESSDENIED;
	// Trying an authentication on an IRCX server
	const char *szPackAvail;
	static BOOL	bLoopPwd = FALSE;

	// If the user does not force an authentication and the server allows anynomous
	// logins, then we just do a regular IRC login
	if (m_bAnonAllowed && (m_nAuthenticationType == authtypeNone || m_nAuthenticationType == authtypePlainText ||
	                       CChatServer::UsesServices(m_nAuthenticationType)))
		return HrIrcLogin(TRUE, (CHAR*) GetMyName(), m_pszUserName, (CHAR*) GetMyRealName(), m_pszPassword);

	if (bForceNextPackage || !bLoopPwd)
		// Go to the next security package
		m_nSecuPackIndex++;

	// The user wants to force an authentication
	if (m_nAuthenticationType == authtypeCustomPackages)
	{
		// We try the user specified packages in sequence
		if (m_nSecuPackIndex <= m_rgszUsrSecuPack.GetUpperBound())
		{
			LPCTSTR szPackToTry = (LPCTSTR) m_rgszUsrSecuPack.GetAt(m_nSecuPackIndex);
			if (stricmp(g_szAnon, szPackToTry))
			{
				// User wants to try a specific package
				// Is this package provided by the server?
				BOOL bAvailable = FALSE;
				for (SHORT nSecuPackIndex = 0; nSecuPackIndex <= m_rgszSvrSecuPack.GetUpperBound(); nSecuPackIndex++)
					if (!_tcsicmp(szPackToTry, (LPCTSTR) m_rgszSvrSecuPack.GetAt(nSecuPackIndex)))
					{
						bAvailable = TRUE;
						szPackAvail = (LPCTSTR) m_rgszSvrSecuPack.GetAt(nSecuPackIndex);
						break;
					}
				if (bAvailable)
				{
					bLoopPwd = !_tcsicmp(szPackAvail, g_szMSN) || !_tcsicmp(szPackAvail, g_szDPA);
					if (FAILED(HrAuthenticate((CHAR*) GetMyUserName(), NULL /* szPassword */, (CHAR*) szPackAvail)))
						// Try next package
						return HrIrcXLogin(TRUE /*bForceNextPackage*/);
					else
						return NOERROR;
				}
				else
					// Try next package
					return HrIrcXLogin(TRUE /*bForceNextPackage*/);
			}
			else
			{
				// User wants to try anonymous
				if (m_bAnonAllowed)
					return HrIrcLogin(TRUE, (CHAR*) GetMyName(), m_pszUserName, (CHAR*) GetMyRealName(), m_pszPassword);
				else
					// Try the next package
					return HrIrcXLogin(TRUE /*bForceNextPackage*/);
			}
		}
		else
		{
			// No more packages available
			goto failure;
		}
	}
	else
	{
		// We try all the server packages in sequence, and then anonymous if allowed
		if (m_nSecuPackIndex <= m_rgszSvrSecuPack.GetUpperBound())
		{
			szPackAvail = (LPCTSTR) m_rgszSvrSecuPack.GetAt(m_nSecuPackIndex);
			bLoopPwd = !_tcsicmp(szPackAvail, g_szMSN) || !_tcsicmp(szPackAvail, g_szDPA);
			if (FAILED(HrAuthenticate((CHAR*) GetMyUserName(), NULL /* szPassword */, (CHAR*) szPackAvail)))
				// Try the next package
				return HrIrcXLogin(TRUE /*bForceNextPackage*/);
			else
				return NOERROR;
		}
		else
		{
			// No more packages available
			// Try anonymous if allowed
			if (m_bAnonAllowed)
				return HrIrcLogin(TRUE, (CHAR*) GetMyName(), m_pszUserName, (CHAR*) GetMyRealName(), m_pszPassword);
			else
				goto failure;
		}
	}

failure:
	// Authentication failed, report error

	// Close the connection
	OnClose(0);

	// Display appropriate error message
	CString strMesg;
	strMesg.LoadString(ID_ERR_NOAUTH);
	AfxMessageBox(strMesg);

	// New connection dialog
	AfxGetMainWnd()->PostMessage(WM_COMMAND, ID_FILE_NEW, 0);
	return NOERROR;
}


HRESULT CIrcSocket::HrIrcSetOper(CHAR *szUserName, CHAR *szPassword)
{
    if (CChatServer::UsesSasl(m_nAuthenticationType)) return E_ACCESSDENIED;
	if (szPassword == NULL || *szPassword == '\0')
	{
		if (!PromptForPassword (szUserName, FALSE))
			return S_FALSE;
		szPassword = m_pszPassword;
	}
	
	CStringA command;
    command.Format("OPER %s %s\r\n", szUserName, szPassword);
    return QueueCredentialLine(*this, command) ? NOERROR : E_FAIL;
}


HRESULT CIrcSocket::HrAuthenticate(CHAR *szUserName, CHAR *szPassword, CHAR *szSecurityPackage)
{
    SEC_WINNT_AUTH_IDENTITY AuthData, *pAuthData;
    INIT_SECURITY_INTERFACE	addrProcISI;
    DWORD					dwSecStatus;
    DWORD					dwLifeTime;

    //  If this is the first authentication attempt then load the SECURITY.DLL and obtain
    //  the security entry point.
	if (!m_pFuncTbl)
	{
        OSVERSIONINFO VerInfo;

        //  Find out which security DLL to use, depending on whether we are on NT or Win95
        VerInfo.dwOSVersionInfoSize = sizeof(OSVERSIONINFO);

		if (!GetVersionEx(&VerInfo))
			return GetLastError();	// REGISB: Might want to have a custom error code

		//  Load the platform specific version of the security dll.
        if (VerInfo.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS)
			m_hSecLib = ::LoadLibrary(_T("SECUR32.DLL"));
        else
			m_hSecLib = ::LoadLibrary(_T("SECURITY.DLL"));

		//  If the security component is not found then fail (this should never happen).
		if (!m_hSecLib)
			return GetLastError();	// REGISB: put correct error code here

		//  Retrieve the security entrypoint.
		addrProcISI = (INIT_SECURITY_INTERFACE) GetProcAddress(m_hSecLib, SECURITY_ENTRYPOINT);       
		if (!addrProcISI)
		{
			FreeLibrary(m_hSecLib);	// REGISB:  UmeshM puts in Chatsock that this call produces a GPF on Win95
			m_hSecLib = NULL;
			return E_FAIL;	// REGISB: put correct error code here
		}

		// Get the SSPI function table
		m_pFuncTbl = (*addrProcISI)();
		if (!m_pFuncTbl)
		{
			FreeLibrary(m_hSecLib); // REGISB:  UmeshM puts in Chatsock that this call produces a GPF on Win95
			m_hSecLib = NULL;
			return E_FAIL;	// REGISB: put correct error code here
		}
	}

    //  If credentials from a previous authentication is still allocated, release.
	CloseSSPI();

    //  If the caller provided a username and password, use them over the default.
    if (szUserName && szPassword)
    {
        AuthData.User = (PBYTE) szUserName;
        AuthData.UserLength = lstrlen(szUserName);
        AuthData.Password = (PBYTE) szPassword;
        AuthData.PasswordLength = lstrlen(szPassword);
        AuthData.Domain = NULL;
        AuthData.DomainLength = 0;
        AuthData.Flags = SEC_WINNT_AUTH_IDENTITY_ANSI;
        pAuthData = &AuthData;
    }
    else
        pAuthData = NULL;

    //  Get a credential handle for this client to use in future SSPI calls.
    //      SEC_E_SECPKG_NOT_FOUND  080090305  - SSPI package not installed.
    dwSecStatus = (*(m_pFuncTbl->AcquireCredentialsHandle)) (NULL, szSecurityPackage, 
                      SECPKG_CRED_OUTBOUND,  NULL, pAuthData, NULL, NULL, 
                      &m_hCredential, &dwLifeTime);
    if (dwSecStatus != NO_ERROR)
        return E_FAIL;	// REGISB: put correct error code here

    //  Remember that a valid credential is available.
	m_bCredential = TRUE;

    //  Send the initial authentication message.
	return HrGenerateAndSendAuthMsg(NULL, szSecurityPackage);
}


//+-------------------------------------------------------------------------------------------
//
//  Method:     HrGenerateAndSendAuthMsg(szBlob, szSecurityPackage)
//
//  Synopsis:   This function calls InitializeSecurityContext to generate 
//              an authentication message and sends it to the ICP server.  
//              It generates different authentication messages depending on 
//              whether there's security token from the server to be used 
//              as input message or not (i.e. whether szBlob is NULL).
//
//  Args:       [szBlob] -- Pointer to blob from the server.
//
//--------------------------------------------------------------------------------------------
HRESULT CIrcSocket::HrGenerateAndSendAuthMsg(CHAR *szBlob, CHAR *szSecurityPackage)
{
    PCtxtHandle		phCurrContext;
    SecBufferDesc	inSecDesc, outSecDesc;
    SecBuffer		inSecBuffer, outSecBuffer;
    PSecBufferDesc	pInSecDesc;
    ULONG			ulContextReq;
    ULONG			ulContextAttrib;
    DWORD			dwExpireTime;
    DWORD			dwStatus;
    BYTE			pbBuffer[4096];
	CHAR			*szStr;
	UINT			cbBlob;
	BYTE			*pb = NULL;
	INT				cb = 0;
	BOOL			bLoop = FALSE;

    if (szBlob == NULL)
    {
        // This is the first time this HrGenerateAndSendAuthMsg() is called, so the
        // message generated will be a NEGOTIATE_MSG.
		ASSERT(!m_bContext);
        phCurrContext = NULL;
        pInSecDesc = NULL;
    }
    else
    {
		if (!bStringToData(szBlob, (PBYTE) szBlob, &cbBlob))
			return E_FAIL;

        // Since we have received a CHALLENGE_MSG from the server, we should
        // generate a AUTHENTICATE_MSG to send to server.
        phCurrContext = &m_hContext;

        // Setup API's input security buffer to pass the client's negotiate
        // message to the SSPI.
        inSecDesc.ulVersion = 0;
        inSecDesc.cBuffers = 1;
        inSecDesc.pBuffers = &inSecBuffer;

        inSecBuffer.cbBuffer = cbBlob;
        inSecBuffer.BufferType = SECBUFFER_TOKEN;
        inSecBuffer.pvBuffer = (PVOID) szBlob;

        pInSecDesc = &inSecDesc;
    }

    // Setup API's output security buffer for receiving challenge message
    // from the SSPI.
    // Pass the client message buffer to SSPI via pvBuffer.

    outSecDesc.ulVersion = 0;
    outSecDesc.cBuffers = 1;
    outSecDesc.pBuffers = &outSecBuffer;

    outSecBuffer.cbBuffer = sizeof(pbBuffer);
    outSecBuffer.BufferType = SECBUFFER_TOKEN;
    outSecBuffer.pvBuffer = pbBuffer;

    ulContextReq = ISC_REQ_CONFIDENTIALITY | ISC_REG_USE_SESSION_KEY;

	// First try using an exisiting session key
	if (m_bAuthFailed)
	{
		ulContextReq |= ISC_REQ_PROMPT_FOR_CREDS;
		if (szBlob)
			m_bAuthFailed = FALSE;
		bLoop = TRUE;
	}

tryAgain:
    // Generate a negotiate/authenticate message to be sent to the server.
    dwStatus = (*(m_pFuncTbl->InitializeSecurityContext)) (
                                &m_hCredential,							// phCredential
                                phCurrContext,							// phContext
                                (CHAR*)GetMyPhysicalServer (),       	// pszTargetName
                                ulContextReq,							// fContextReq
                                0L,										// reserved1
                                SECURITY_NATIVE_DREP,					// TargetDataRep
                                pInSecDesc,								// pInput
                                0L,										// reserved2
                                &m_hContext,							// phNewContext
                                &outSecDesc,							// pOutput negotiate msg
                                &ulContextAttrib,						// pfContextAttribute
                                &dwExpireTime);							// ptsLifeTime

	if (dwStatus == SEC_E_NO_CREDENTIALS && !bLoop)
	{
		// No existing credentials. Prompt for credentials
		bLoop = TRUE;
		ulContextReq |= ISC_REQ_PROMPT_FOR_CREDS;
		goto tryAgain;
	}

	if (FAILED(dwStatus))
	{
		m_bAuthFailed = FALSE;
		SecureZeroMemory(pbBuffer, sizeof(pbBuffer));
		return E_FAIL;
	}

	m_bContext = TRUE;

	const BOOL encoded = bDataToString((PBYTE)outSecBuffer.pvBuffer, (UINT)outSecBuffer.cbBuffer, &szStr, TRUE);
    SecureZeroMemory(pbBuffer, sizeof(pbBuffer));
    if (!encoded) return E_OUTOFMEMORY;

    CStringA command;
    command.Format("AUTH %s %s :%s\r\n", szSecurityPackage, szBlob ? "S" : "I", szStr);
    SecureZeroMemory(szStr, strlen(szStr));
    delete [] szStr;
    return QueueCredentialLine(*this, command) ? NOERROR : E_FAIL;
}


void CIrcSocket::ReceivePlain(const unsigned char* bytes, size_t length) {
    const UINT generation = TransportGeneration();
    while (length && generation == TransportGeneration()) {
        const size_t pending = strlen(m_szInput);
        const auto* newline = static_cast<const unsigned char*>(memchr(bytes, '\n', length));
        const size_t take = newline ? size_t(newline - bytes) + 1 : length;
        const auto limit = static_cast<size_t>(m_nMaxMsgLength);
        if (!m_extendedRoomFrame.empty() || (AuthenticatedAccount() && m_roomPolicies->active() &&
              (take > limit - pending || (!newline && pending + take == limit)))) {
            // Keep the legacy parser's negotiated buffer limit. Only structured
            // encrypted traffic can take the larger, separately bounded path.
            constexpr size_t maxFrame = 8191 + 512;
            if (!AuthenticatedAccount() || memchr(bytes, '\0', take) ||
                pending > maxFrame - m_extendedRoomFrame.size() ||
                take > maxFrame - pending - m_extendedRoomFrame.size()) {FailWrite(WSAEMSGSIZE);return;}
            if (pending) {m_extendedRoomFrame.append(m_szInput,pending);m_szInput[0]='\0';}
            m_extendedRoomFrame.append(reinterpret_cast<const char*>(bytes),take);
            bytes += take;
            length -= take;
            if (newline) {
                std::string frame;
                frame.swap(m_extendedRoomFrame);
                const auto parsed = ircv3::parse(frame);
                const auto tagEnd = frame.front()=='@' ? frame.find(' ') : std::string::npos;
                const bool classicSize = tagEnd!=std::string::npos && frame.size()-tagEnd-1<=limit;
                if (!parsed || (!classicSize && _stricmp(parsed->command.c_str(), "E2EEGROUP") != 0 &&
                    parsed->command != "E2EE.COMMIT" && parsed->command != "E2EE.WELCOME" && parsed->command != "E2EE.KEYPACKAGE" &&
                    !((!_stricmp(parsed->command.c_str(), "PRIVMSG") || !_stricmp(parsed->command.c_str(), "NOTICE")) && ircv3::encrypted_room_message(*parsed)))) {
                    FailWrite(WSAEMSGSIZE);return;
                }
                ProcessMessage(frame.data());
            }
            continue;
        }
        if (take > size_t(m_nMaxMsgLength) - pending || (!newline && take + pending == size_t(m_nMaxMsgLength)) ||
            memchr(bytes, '\0', take)) { FailWrite(WSAEMSGSIZE); return; }
        memcpy(m_szInput + pending, bytes, take);
        m_szInput[pending + take] = '\0';
        bytes += take;
        length -= take;
        if (newline) {
            memcpy(m_szMessage, m_szInput, pending + take + 1);
            m_szInput[0] = '\0';
            ProcessMessage(m_szMessage);
        }
    }
}

void CIrcSocket::OnConnect(int nErrorCode) {
	CConnectionScope scope(ConnectionOfSocket(this));
	TRACE("Connecting (code = %d)...\n", nErrorCode);
	if (nErrorCode) {  // couldn't connect
		GetIrcProto()->SetConnectionStatus(CX_DISCONNECTED);
		CString strMesg;
		strMesg.LoadString(ID_ERR_CONNECT);
//		setupDlg.nWhatFailed = PORT;
		VERIFY(ReplaceToken(strMesg, CString("%1"), GetMyServer()));
		AfxMessageBox(strMesg);
		InitializeServerConnection(&g_enterInfo, &g_bCXPrompt);
		return;
	}
    BeginTransport();
}

void CIrcSocket::ConfigureRoomPolicies(bool onyx) {
    m_roomPolicies->reset(onyx);
}

static bool s_policyStatusShown = false;

static void ShowRoomPolicyStatus() {
    if (auto* frame=DYNAMIC_DOWNCAST(CFrameWnd,AfxGetMainWnd())) {
        frame->SetMessageText("Onyx sending is locked until a verified TLS server confirms room encryption permits plaintext.");
        s_policyStatusShown = true;
    }
}

static bool PacedLine(const char* line) {
    std::string verb(line ? line : "");
    if (!verb.empty() && verb[0] == '@') verb.erase(0, verb.find(' ') == std::string::npos ? verb.size() : verb.find(' ') + 1);
    verb = verb.substr(0, verb.find_first_of(" \r\n"));
    for (auto& c : verb) c = char(toupper(static_cast<unsigned char>(c)));
    static const char* const immediate[] = {"PONG", "PING", "CAP", "AUTHENTICATE", "PASS", "USER", "QUIT",
        "CHATHISTORY", "MARKREAD", "TAGMSG", "BATCH", "SESSION", "E2EEKEY", "E2EE", "E2EEGROUP", "MLS",
        "ISIRCX", "IRCX", "AUTH", "PROP"};
    for (const char* name : immediate)
        if (verb == name) return false;
    return !verb.empty();
}

// What the client sends for you is paced like the server's own flood limit:
// a short burst, then about a line every two seconds. Protocol replies, and
// encrypted rooms, go at once. Lines that wait are checked again when sent.
BOOL CIrcSocket::QueuePacedLine(const char* line) {
    if (!line) return FALSE;
    // Only what you send uses the allowance; protocol replies do not.
    const bool paced = PacedLine(line);
    if (!m_floodState->guard.settings().pace || !paced || m_roomPolicies->active() ||
        (m_floodState->waiting.empty() && m_floodState->guard.sendDelay(strlen(line)).count() == 0)) {
        if (paced) m_floodState->guard.sent(strlen(line));
        return QueueLine(line);
    }
    if (m_floodState->waiting.size() >= 200) return FALSE;
    // No status message: the status bar carries the connection's own state.
    m_floodState->waiting.push_back(line);
    if (m_floodState->waiting.size() == 1) SendPacedLines();
    return TRUE;
}

void CIrcSocket::SendPacedLines() {
    CWnd* wnd = TimerWindow();
    if (wnd) wnd->KillTimer(ID_FLOOD_PACE);
    while (!m_floodState->waiting.empty()) {
        if (m_hSocket == INVALID_SOCKET) { m_floodState->waiting.clear(); return; }
        const size_t bytes = m_floodState->waiting.front().size();
        const auto wait = m_floodState->guard.sendDelay(bytes);
        if (wait.count() > 0) {
            if (!wnd || !wnd->SetTimer(ID_FLOOD_PACE, UINT(wait.count()) + 5, nullptr)) m_floodState->waiting.clear();
            return;
        }
        const std::string next = m_floodState->waiting.front();
        m_floodState->waiting.pop_front();
        m_floodState->guard.sent(bytes);
        QueueLine(next.c_str());
    }
}

// Incoming flood protection, ahead of the classic parser. Joins, leaves and
// nick changes are only counted (the room must still track them); flooded
// messages and CTCP requests are dropped, so a CTCP flood is never answered.
// The Automation options page sets on/off and how many lines in how long.
bool CIrcSocket::FloodBlocked(const char* szLine) {
    auto& settings = m_floodState->guard.settings();
    settings = FloodSettings();  // the Flood Protection dialog's settings
    settings.enabled = (theApp.m_uFloodFlags & FLOOD_IGNORE) != 0;
    if (theApp.m_uFloodCount > 1) settings.lines = theApp.m_uFloodCount;
    if (theApp.m_uFloodInterval > 0) settings.lineSeconds = theApp.m_uFloodInterval;
    const auto message = ircv3::parse(szLine);
    if (!message || message->tags.count("batch") || ircv3::encrypted_room_message(*message)) return false;
    const auto bang = message->prefix.find('!');
    if (bang == std::string::npos) return false;  // servers and services
    const std::string who = message->prefix.substr(0, bang);
    if (!_stricmp(who.c_str(), GetMyNickName())) return false;
    const auto& p = message->parameters;
    const auto is = [&](const char* name) { return !_stricmp(message->command.c_str(), name); };
    comic_flood::Event event;
    std::string text;
    if ((is("PRIVMSG") || is("NOTICE")) && p.size() >= 2) {
        text = p.back();
        event = !text.empty() && text[0] == '\001' && text.compare(0, 8, "\001ACTION ") != 0
            ? (is("NOTICE") ? comic_flood::Event::ctcpReply : comic_flood::Event::ctcp)
            : comic_flood::Event::message;
    } else if (is("JOIN")) event = comic_flood::Event::join;
    else if (is("PART") || is("QUIT")) event = comic_flood::Event::part;
    else if (is("NICK") && !p.empty()) { event = comic_flood::Event::nick; text = p[0]; }
    else return false;
    const auto verdict = m_floodState->guard.incoming(event, who, message->prefix.substr(bang + 1), text);
    if (verdict.ignoredNow) {
        CString notice;
        notice.Format("Flood protection: ignoring %s (%s) for %d minutes for flooding with %s. /unignore %s lets them back.",
                      verdict.mask.c_str(), who.c_str(), settings.ignoreMinutes, verdict.reason.c_str(), who.c_str());
        CIrcPrint ircPrint;
        ircPrint.SetFormat(PT_NOTINIT, NULL, ui::Tone::Text, 0, TRUE);
        AddToStatus(ircPrint, notice);
        if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd())) frame->SetMessageText(notice);
    }
    return verdict.drop && event != comic_flood::Event::join && event != comic_flood::Event::part &&
           event != comic_flood::Event::nick;
}

bool CIrcSocket::MaySendTo(const char* target) {
    if (target && m_roomPolicies->allows(target)) {
        // The lock is gone: take its notice off the status bar.
        if (s_policyStatusShown) {
            s_policyStatusShown = false;
            if (auto* frame=DYNAMIC_DOWNCAST(CFrameWnd,AfxGetMainWnd())) frame->SetMessageText(AFX_IDS_IDLEMESSAGE);
        }
        return true;
    }
    ShowRoomPolicyStatus();
    return false;
}

// These commands can replace the server-side owner on an already registered connection.
// Select another account by reconnecting through the verified SASL profile.
static bool ChangesAccountOwner(const ircv3::Message& message) {
    const auto is = [&](const char* name) { return !_stricmp(message.command.c_str(), name); };
    if (is("AUTH") || is("AUTHENTICATE") || is("IDENTIFY") || is("REGISTER") || is("LOGOUT"))
        return true;
    const auto& p = message.parameters;
    if (p.empty()) return false;
    if (is("WEBAUTHN")) return !_stricmp(p[0].c_str(), "AUTH") || !_stricmp(p[0].c_str(), "AUTH-FINISH");
    if (is("RECOVERYCODES")) return !_stricmp(p[0].c_str(), "LOGIN");
    bool nickService = is("NS") || is("NICKSERV");
    const std::string* request = &p[0];
    if (is("PRIVMSG") && p.size() == 2) {
        const auto at = p[0].find('@');
        nickService = !_stricmp(p[0].substr(0, at).c_str(), "NickServ");
        request = &p[1];
    }
    if (!nickService) return false;
    const auto sub = request->substr(0, request->find(' '));
    return !_stricmp(sub.c_str(), "IDENTIFY") || !_stricmp(sub.c_str(), "ID") ||
           !_stricmp(sub.c_str(), "REGISTER") || !_stricmp(sub.c_str(), "LOGIN") || !_stricmp(sub.c_str(), "LOGOUT");
}

BOOL CIrcSocket::QueueLine(const char* line) {
    if (CChatServer::UsesSasl(m_nAuthenticationType)) {
        if (!line || !VerifiedTls() || m_accountFailed) return FALSE;
        const auto message = ircv3::parse(line);
        if (!message || !message->prefix.empty()) return FALSE;
        if (!m_accountRegistered && !(message->command == "PONG" || message->command == "QUIT" ||
                                      message->command == "NICK")) return FALSE;
        if (m_accountRegistered && ChangesAccountOwner(*message)) {
            if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd()))
                frame->SetMessageText("To change the signed-in account, reconnect with its server profile.");
            return FALSE;
        }
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
        // Untagged device replies belong exclusively to the active review dialog.
        if (CanReviewDevices() && (message->command == "E2EEKEY" || message->command == "E2EEGROUP")) return FALSE;
#endif
    }
    // The wire is UTF-8: text typed in the Windows code page is converted.
    std::string utf8;
    if (line) {
        bool ascii = true;
        for (const char* at = line; *at && ascii; ++at) ascii = static_cast<unsigned char>(*at) < 0x80;
        if (!ascii && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, nullptr, 0)) {
            const int wide = MultiByteToWideChar(CP_ACP, 0, line, -1, nullptr, 0);
            std::wstring text(wide, L'\0');
            MultiByteToWideChar(CP_ACP, 0, line, -1, &text[0], wide);
            const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
            utf8.assign(size, '\0');
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, &utf8[0], size, nullptr, nullptr);
            utf8.resize(strlen(utf8.c_str()));
            line = utf8.c_str();
        }
    }
    if (!HasQueuedOutput()) m_roomPolicies->output_drained();
    if (!line || !m_roomPolicies->outbound(line)) {
        ShowRoomPolicyStatus();
        return FALSE;
    }
    if (HasQueuedOutput() && !m_roomPolicies->queued_allowed()) {FailWrite(WSAEACCES); return FALSE;}
    const BOOL accepted=CClassicIrcTransport::QueueLine(line);
    if (accepted) NoteSentLine(line);
    if (!HasQueuedOutput()) m_roomPolicies->output_drained();
    return accepted;
}

#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
#include "onyx_native/review_bridge.h"
#include "onyx_native/private_pose.h"
#ifdef COMIC_CHAT_NATIVE_VIEWPORT_ACCEPTANCE
#include "onyx_native/private_balloon.h"
#ifdef COMIC_CHAT_NATIVE_NAVIGATION_ACCEPTANCE
#include "onyx_native/private_continuation.h"
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
#include "onyx_native/private_pair_panel.h"
#endif
#endif
#endif
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
// classic_onyx_review.dll (and the Qt it uses) is delay-loaded: without it the
// client still starts, and device review, protected rooms and calls stay off.
static bool NativeReviewLoaded() {
    static const bool loaded = LoadLibraryW(L"classic_onyx_review.dll") != nullptr;
    return loaded;
}
static const bool nativeReviewAtStart = NativeReviewLoaded();  // load it as the client starts, when it is there
#endif
bool CIrcSocket::CanReviewDevices() const {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    return NativeReviewLoaded() && AuthenticatedAccount() && m_hSocket != INVALID_SOCKET && !m_accountServer.empty() &&
           m_roomPolicies->active() && m_capabilities->auth() == ircv3::Capabilities::Auth::authenticated;
#else
    return false;
#endif
}
int CIrcSocket::SendDeviceCommand(void* owner, UINT generation, const char* cmd, size_t length) {
    auto& socket = *static_cast<CIrcSocket*>(owner);
    if (!socket.m_nativeReview || !socket.CanReviewDevices() || socket.TransportGeneration()!=generation ||
        !cmd || !length || length>510) return false;
    const std::string_view line(cmd,length);
    const auto message = ircv3::parse(line);
    if (!message || !message->prefix.empty() || !message->tags.empty() || message->command!="E2EEKEY")
        return false;
    const auto& p = message->parameters;
    if (!(p.size()==2 && (p[0]=="LIST" || p[0]=="DEL")) &&
        !(p.size()==4 && p[0]=="ADD" && p[2]=="onyx-ogc1-v1")) return false;
    return socket.CClassicIrcTransport::QueueLine((std::string(line)+"\r\n").c_str());
}
bool CIrcSocket::AttachNativeReview(CWnd* owner) {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    if (!CanReviewDevices() || !owner || !owner->GetSafeHwnd()) return false;
    if (!m_nativeReview) {
        CString address;
        UINT port = 0;
        if (!GetPeerName(address,port) || !port || port>65535) return false;
        m_nativeReview=cc_review_create(owner->GetSafeHwnd(),this,TransportGeneration(),TlsHostname(),
            static_cast<unsigned short>(port),m_accountServer.c_str(),AuthenticatedAccount(),SendDeviceCommand);
        if (!m_nativeReview) return false;
        if (!owner->SetTimer(ID_ONYX_DEVICE_POLL,50,nullptr)) {ResetDeviceReview();return false;}
    }
    return true;
#else
    (void)owner;
    return false;
#endif
}
void CIrcSocket::ShowDeviceReview(CWnd* owner) {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    if (AttachNativeReview(owner)) cc_review_present(m_nativeReview);
#else
    (void)owner;
#endif
}
#include "onyx_native/group_socket.inc"
bool CIrcSocket::CanCall(const char* room) const {
    // Native media is unencrypted: only a joined room whose verified policy
    // currently permits plaintext, on an authenticated TLS session, may use it.
    return room && *room && strlen(room) <= 128 && (*room == '#' || *room == '&') && AuthenticatedAccount() &&
           m_hSocket != INVALID_SOCKET && !m_accountServer.empty() && !m_accountNick.empty() &&
           m_roomPolicies->active() && m_capabilities->auth() == ircv3::Capabilities::Auth::authenticated &&
           VerifiedTls() && m_roomPolicies->allows(room) &&
           m_roomPolicies->encryption(room) != ircv3::RoomEncryption::required;
}
bool CIrcSocket::DescribeCall(const char* room, onyx_link::Session& session) const {
    if (!CanCall(room)) return false;
    sockaddr_storage peer = {};
    int length = sizeof(peer);
    char address[INET6_ADDRSTRLEN] = {};
    if (getpeername(m_hSocket, reinterpret_cast<sockaddr*>(&peer), &length) != 0 ||
        getnameinfo(reinterpret_cast<sockaddr*>(&peer), length, address, sizeof(address), nullptr, 0, NI_NUMERICHOST) != 0)
        return false;
    session.socket = this;
    session.generation = TransportGeneration();
    session.nick = m_accountNick;
    session.server = m_accountServer;
    session.tlsHost = TlsHostname() ? TlsHostname() : "";
    session.peerAddress = address;
    return true;
}
bool CIrcSocket::SendCallLine(UINT generation, const char* room, const char* line, size_t length) {
    if (TransportGeneration() != generation || !CanCall(room)) return false;
    if (!line || !length || length > 510) return false;
    const std::string_view raw(line, length);
    if (raw.find_first_of("\r\n\0", 0, 3) != raw.npos) return false;
    const auto message = ircv3::parse(raw);
    if (!message || !message->prefix.empty() || !message->tags.empty()) return false;
    const auto& p = message->parameters;
    // The call dialog sends only its MEDIA verbs for this room and its own PING barrier.
    const bool media = message->command == "MEDIA" && p.size() >= 2 && p[1] == room && !p[0].empty() &&
                       p[0].find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ-") == std::string::npos;
    const bool barrier = message->command == "PING" && p.size() == 1 && p[0].starts_with("comic-media-") &&
                         p[0].size() <= 64;
    return (media || barrier) && QueueLine((std::string(raw) + "\r\n").c_str());
}
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
int CIrcSocket::RoomCallOperation(void* owner, unsigned generation, int operation, const char* room,
                             const char* line, size_t length) {
    auto& socket = *static_cast<CIrcSocket*>(owner);
    if (operation == call_allowed) return socket.TransportGeneration() == generation && socket.CanCall(room);
    return operation == call_send && socket.SendCallLine(generation, room, line, length);
}
#endif
// The protected build's Qt bridge has its own call window, with its device
// locks, beside its protected rooms; it keeps that one while the bridge loads.
// Every other build opens the client's own call window.
bool CIrcSocket::ShowRoomCall(CWnd* owner, const char* room) {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    if (CanCall(room) && AttachNativeReview(owner) && !m_accountNick.empty()) {
        CString address;
        UINT port = 0;
        if (!GetPeerName(address, port)) return false;
        const cc_native_call_host host = [](void* socket, uint32_t generation, cc_call_operation operation,
                                            const char* target, const char* line, size_t length) {
            return RoomCallOperation(socket, generation, operation, target, line, length);
        };
        return cc_review_call_present(m_nativeReview, host, room, m_accountNick.c_str(), address) != 0;
    }
#endif
    return OpenOnyxCall(owner, room);
}
namespace onyx_link {
namespace {
// The call's connection, if it is still open.
CIrcSocket* SocketOf(const void* socket) {
    for (int i = 0; i < ConnectionCount(); ++i)
        if (CServerConnection* conn = ConnectionAt(i))
            if (conn->m_sock && conn->m_sock == socket) return conn->m_sock;
    return nullptr;
}
}
bool Describe(const char* room, Session& session) {
    return serverConn.DescribeCall(room, session);
}
bool Allowed(const Session& session, const char* room) {
    const CIrcSocket* socket = SocketOf(session.socket);
    return socket && socket->CallAllowed(session.generation, room);
}
bool Send(const Session& session, const char* room, const std::string& line) {
    CIrcSocket* socket = SocketOf(session.socket);
    return socket && socket->SendCallLine(session.generation, room, line.c_str(), line.size());
}
}
void CIrcSocket::PollDeviceReview() {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    if (m_nativeReview && !CanReviewDevices()) ResetDeviceReview();
    if ((!NativeReviewLoaded() || !cc_review_poll()) && !m_nativeReview)
        if (auto* window = AfxGetMainWnd()) window->KillTimer(ID_ONYX_DEVICE_POLL);
#endif
}
void CIrcSocket::ResetDeviceReview() {
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
    m_groupQueued = false;
    if (m_nativeReview) {
        auto* old = m_nativeReview;
        m_nativeReview = nullptr;
        // The existing MFC timer releases the retired review on a safe outer message turn.
        cc_review_reset(old);
    }
#endif
}
void CIrcSocket::Close() {
    if (m_hSocket != INVALID_SOCKET) ScriptsDisconnected();
    m_extendedRoomFrame.clear();
    ResetDeviceReview();
    CClassicIrcTransport::Close();
}

void CIrcSocket::EndAccountTimer() {
    if (m_accountDeadline) {
        if (auto* wnd = TimerWindow()) wnd->KillTimer(ID_SASL_TIMEOUT);
        m_accountDeadline = 0;
    }
}

const char* CIrcSocket::AuthenticatedAccount() const {
    return VerifiedTls() && m_accountRegistered && !m_accountFailed ? m_confirmedAccount.c_str() : nullptr;
}

void CIrcSocket::FailAccount() {
    m_scram.reset();
    m_secondFactorPending = m_identifyPending = false;
    SecureZeroMemory(m_heldWelcome.data(), m_heldWelcome.size());
    m_heldWelcome.clear();
    if (m_roomPolicies->active()) m_roomPolicies->reset(true);
    ResetDeviceReview();
    EndAccountTimer();
    FreePassword(m_pszPassword);
    m_accountFailed = true;
    m_accountRegistered = false;
    m_confirmedAccount.clear();
    FailWrite(WSAEACCES);
}

bool CIrcSocket::StartServicesLogin() {
    m_servicesPending = false;
    if (!CChatServer::UsesServices(m_nAuthenticationType) || !m_pszPassword || !*m_pszPassword) return false;
    const char* nick = GetMyName();
    CStringA account = m_pszUserName && *m_pszUserName ? m_pszUserName : (nick ? nick : "");
    if (strpbrk(account, " \r\n") || strpbrk(m_pszPassword, "\r\n")) return false;
    CStringA command;
    switch (m_nAuthenticationType) {
    case CChatServer::authtypeNickServ:
        m_servicesNick = "NickServ";
        // Anope and Atheme take the account first; without one, the current nick.
        if (m_pszUserName && *m_pszUserName) command.Format("PRIVMSG NickServ :IDENTIFY %s %s\r\n", (LPCSTR) account, m_pszPassword);
        else command.Format("PRIVMSG NickServ :IDENTIFY %s\r\n", m_pszPassword);
        break;
    case CChatServer::authtypeQuakeNetQ:
        m_servicesNick = "Q";
        command.Format("PRIVMSG Q@CServe.quakenet.org :AUTH %s %s\r\n", (LPCSTR) account, m_pszPassword);
        break;
    case CChatServer::authtypeAuthServ:
        m_servicesNick = "AuthServ";
        command.Format("PRIVMSG AuthServ@Services.GameSurge.net :AUTH %s %s\r\n", (LPCSTR) account, m_pszPassword);
        break;
    case CChatServer::authtypeUndernetX:
        m_servicesNick = "X";
        command.Format("PRIVMSG X@channels.undernet.org :LOGIN %s %s\r\n", (LPCSTR) account, m_pszPassword);
        break;
    default:
        return false;
    }
    if (!QueueCredentialLine(*this, command)) return false;
    // The password has done its job; a reconnect asks again unless it is remembered.
    FreePassword(m_pszPassword);
    if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd()))
        frame->SetMessageText(CString("Signing in with ") + m_servicesNick.c_str() + "...");
    auto* wnd = TimerWindow();
    if (!wnd || !wnd->SetTimer(ID_SERVICES_TIMEOUT, 8000, nullptr)) return false;
    m_servicesPending = true;
    return true;
}

// The services' answer: 900 (logged in), or a notice from the service that
// says it worked or did not. Anything else from it (such as "this nickname is
// registered") is not an answer.
void CIrcSocket::NoteServicesReply(const ircv3::Message& m) {
    if (m.command == "900" || m.command == "901") { FinishServicesLogin(); return; }
    if (_stricmp(m.command.c_str(), "NOTICE") || m.parameters.size() < 2) return;
    const std::string from = m.prefix.substr(0, m.prefix.find('!'));
    if (_stricmp(from.c_str(), m_servicesNick.c_str())) return;
    CString text(m.parameters.back().c_str());
    text.MakeLower();
    static const char* const answers[] = { "identif", "logged in", "recogni", "accepted", "authenticat",
                                           "successful", "incorrect", "invalid", "fail", "denied",
                                           "not registered", "isn't registered", "wrong", "bad password" };
    for (const char* answer : answers)
        if (text.Find(answer) >= 0) { FinishServicesLogin(); return; }
}

void CIrcSocket::FinishServicesLogin() {
    if (!m_servicesPending) return;
    m_servicesPending = false;
    if (auto* wnd = TimerWindow()) wnd->KillTimer(ID_SERVICES_TIMEOUT);
    if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd())) frame->SetMessageText(AFX_IDS_IDLEMESSAGE);
    if (GetIrcProto() && GetIrcProto()->GetConnectionStatus() != CX_DISCONNECTED)
        GetIrcProto()->OnLogin();
}

void CIrcSocket::ServicesTimeout() {
    FinishServicesLogin();
}

bool CIrcSocket::IsOnyx() const { return m_roomPolicies && m_roomPolicies->active(); }

void CIrcSocket::AccountTimeout() {
    if (m_accountDeadline && GetTickCount64() >= m_accountDeadline) FailAccount();
}

void CIrcSocket::BeginAccountLogin(const char* nick, const char* realName) {
    const bool external = m_nAuthenticationType == CChatServer::authtypeSaslExternal;
    // SASL EXTERNAL proves the account with the TLS client certificate alone.
    const bool account = external ? HasClientIdentity() && !ClientFingerprint().IsEmpty() :
                                    m_pszUserName && *m_pszUserName && !strpbrk(m_pszUserName, " \r\n");
    if (!VerifiedTls() || !nick || !*nick || strpbrk(nick, " :\r\n") || !account ||
        !realName || strpbrk(realName, "\r\n")) {
        FailAccount();
        return;
    }
    const std::string nickLine = std::string("NICK ") + nick + "\r\n";
    std::string ident = "comicchat";
    if (!theApp.m_strEmail.IsEmpty()) {
        std::string custom;
        for (const char* p = GetMyUserName(); p && *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if (c <= ' ' || c == ':' || c == 0x7f) continue;
            if (custom.size() >= 64) break;
            custom.push_back(*p);
        }
        if (!custom.empty()) ident = std::move(custom);
    }
    const std::string userLine = "USER " + ident + " 0 * :" + realName + "\r\n";
    if (nickLine.size() > 512 || userLine.size() > 512) { FailAccount(); return; }
    if (!external && (!m_pszPassword || !*m_pszPassword)) {
        const auto generation = TransportGeneration();
        auto* connecting = CurrentConnector().GetConnectingServer();
        CChatPasswordDialog dlg(connecting ? connecting->m_pszName : GetMyPhysicalServer(), m_pszUserName, FALSE);
        dlg.m_accountAuth = m_nAuthenticationType;
        const bool accepted = theApp.DoModalDlg(&dlg) == IDOK;
        const int length = dlg.m_strPassword.GetLength();
        char* bytes = dlg.m_strPassword.GetBuffer();
        if (generation == TransportGeneration() && accepted && length) {
            FreePassword(m_pszPassword);
            m_pszPassword = strdup(bytes);
        }
        SecureZeroMemory(bytes, length);
        dlg.m_strPassword.ReleaseBuffer(0);
        if (generation != TransportGeneration()) return;
        if (!accepted || !m_pszPassword || !*m_pszPassword) { FailAccount(); return; }
    }

    // Passwords try SCRAM first. PLAIN stays as the fallback because Onyx only
    // holds a SCRAM verifier after the account has signed in since a restart.
    // Or the one mechanism the server profile names.
    const char* mechanism = CChatServer::SaslMechanisms(m_nAuthenticationType);
    m_scram.reset();
    m_scramAnswered = m_scramFinalAck = m_secondFactorPending = m_identifyPending = false;
    m_heldWelcome.clear();
#ifdef COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
    const auto start = m_capabilities->begin({"message-tags","account-tag","echo-message","multi-prefix"},mechanism);
#else
    // Every member status, not only the highest, so ranks the classic list lacks still parse.
    const auto start = m_capabilities->begin({"multi-prefix","server-time","message-tags","batch",
                                              "draft/chathistory","draft/react","draft/reply","chghost"}, mechanism);
#endif
    auto* wnd = TimerWindow();
    m_accountDeadline = GetTickCount64() + 30000;
    if (!wnd ||
        !wnd->SetTimer(ID_SASL_TIMEOUT, 1000, nullptr) ||
        !CClassicIrcTransport::QueueLine((start + "\r\n").c_str()) ||
        !CClassicIrcTransport::QueueLine(nickLine.c_str()) || !CClassicIrcTransport::QueueLine(userLine.c_str())) {
        FailAccount();
        return;
    }
    m_bRegistered = TRUE; // NICK and USER sent. The welcome callback still waits for account proof.
}

namespace {
// The classic controls use the active Windows code page. SASL strings use UTF-8.
bool AppendUtf8(std::vector<BYTE>& raw, LPCSTR input) {
    if (!input) return false;
    const size_t size = strlen(input);
    if (!size || size > 2048) return false;
    std::vector<wchar_t> wide(size);
    const int units = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, input, static_cast<int>(size),
                                          wide.data(), static_cast<int>(size));
    const int bytes = units ? WideCharToMultiByte(CP_UTF8, 0, wide.data(), units, nullptr, 0, nullptr, nullptr) : 0;
    const size_t offset = raw.size();
    if (bytes) raw.resize(offset + bytes);
    const bool ok = bytes && WideCharToMultiByte(CP_UTF8, 0, wide.data(), units,
                      reinterpret_cast<char*>(raw.data() + offset), bytes, nullptr, nullptr) == bytes;
    SecureZeroMemory(wide.data(), wide.size() * sizeof(wchar_t));
    return ok;
}
}

// Sends one SASL response in 400-byte AUTHENTICATE chunks and wipes it.
bool CIrcSocket::QueueAuthenticate(std::vector<BYTE>& raw, bool valid) {
    int size = ATL::Base64EncodeGetRequiredLength(static_cast<int>(raw.size()), ATL_BASE64_FLAG_NOCRLF);
    std::vector<char> encoded(size);
    bool ok = valid && ATL::Base64Encode(raw.data(), static_cast<int>(raw.size()), encoded.data(), &size, ATL_BASE64_FLAG_NOCRLF);
    SecureZeroMemory(raw.data(), raw.size());
    for (int pos = 0; ok && pos < size; pos += 400) {
        char frame[416] = "AUTHENTICATE ";
        const int length = min(size - pos, 400);
        memcpy(frame + 13, encoded.data() + pos, length);
        memcpy(frame + 13 + length, "\r\n", 3);
        // Write straight to verified TLS. Neither UI nor raw IRC logging sees the proof.
        ok = CClassicIrcTransport::QueueLine(frame) != FALSE;
        SecureZeroMemory(frame, sizeof(frame));
    }
    SecureZeroMemory(encoded.data(), encoded.size());
    if (ok && size % 400 == 0) ok = CClassicIrcTransport::QueueLine("AUTHENTICATE +\r\n") != FALSE;
    return ok;
}

bool CIrcSocket::SendAccountProof() {
    const std::string& mechanism = m_capabilities->mechanism();
    if (mechanism == "EXTERNAL")
        return VerifiedTls() && HasClientIdentity() && CClassicIrcTransport::QueueLine("AUTHENTICATE +\r\n") != FALSE;
    if (!VerifiedTls()) return false;
    std::vector<BYTE> raw;
    if (ircv3::Scram::supported(mechanism)) {
        const auto challenge = m_capabilities->server_data();
        if (!challenge) return false;
        std::string message;
        if (challenge->empty()) {
            std::vector<BYTE> user, password;
            if (!m_pszPassword || !AppendUtf8(user, m_pszUserName) || !AppendUtf8(password, m_pszPassword)) {
                SecureZeroMemory(password.data(), password.size());
                return false;
            }
            BYTE random[18];
            const bool seeded = SystemFunction036(random, sizeof random) != FALSE;
            int nonceSize = ATL::Base64EncodeGetRequiredLength(sizeof random, ATL_BASE64_FLAG_NOCRLF);
            std::string nonce(nonceSize, '\0');
            const bool encoded = seeded && ATL::Base64Encode(random, sizeof random, nonce.data(), &nonceSize, ATL_BASE64_FLAG_NOCRLF);
            SecureZeroMemory(random, sizeof random);
            nonce.resize(encoded ? nonceSize : 0);
            try {
                if (encoded)
                    m_scram = std::make_unique<ircv3::Scram>(mechanism, std::string(user.begin(), user.end()),
                        std::string_view(reinterpret_cast<const char*>(password.data()), password.size()), nonce);
            } catch (const std::invalid_argument&) { m_scram.reset(); }
            SecureZeroMemory(password.data(), password.size());
            if (!m_scram) return false;
            m_scramAnswered = false;
            message = m_scram->client_first();
        } else if (m_scram && !m_scramAnswered) {
            auto reply = m_scram->respond(*challenge);
            if (!reply) return false;
            m_scramAnswered = true;
            message = std::move(*reply);
        } else {
            // The server must prove it holds this account's verifier.
            const bool proven = m_scram && m_scram->verify(*challenge);
            m_scram.reset();
            if (!proven) return false;
            m_scramFinalAck = true;
            return CClassicIrcTransport::QueueLine("AUTHENTICATE +\r\n") != FALSE;
        }
        raw.assign(message.begin(), message.end());
        SecureZeroMemory(message.data(), message.size());
        return QueueAuthenticate(raw, true);
    }
    if (!m_pszPassword) return false;
    if (mechanism == "PLAIN") raw.push_back(0);
    if (!AppendUtf8(raw, m_pszUserName)) return false;
    raw.push_back(0);
    const bool valid = AppendUtf8(raw, m_pszPassword);
    return QueueAuthenticate(raw, valid);
}

// Onyx accounts with two-factor sign-in finish with IDENTIFY after registration.
// The prompt runs from a timer, never inside a network read.
const ircv3::ServerSyntax& CIrcSocket::Syntax() const { return *m_syntax; }

// ISUPPORT tokens sit between the nickname and the trailing text.
void CIrcSocket::NoteIsupport(const char *szLine) {
    const auto message = szLine ? ircv3::parse(szLine) : std::nullopt;
    if (message && message->command == "005" && message->parameters.size() > 2) {
        m_syntax->apply_isupport(std::vector<std::string>(message->parameters.begin() + 1, message->parameters.end() - 1));
        for (size_t i = 1; i + 1 < message->parameters.size(); ++i) {
            const std::string& token = message->parameters[i];
            if (_strnicmp(token.c_str(), "NETWORK=", 8) || token.size() <= 8) continue;
            // ISUPPORT escapes spaces and the like as \xHH.
            std::string name;
            for (size_t k = 8; k < token.size(); ++k) {
                if (token[k] == '\\' && k + 3 < token.size() && token[k + 1] == 'x') {
                    name += static_cast<char>(strtol(token.substr(k + 2, 2).c_str(), nullptr, 16));
                    k += 3;
                } else name += token[k];
            }
            if (name.empty() || name.size() > 64) continue;
            m_network = name.c_str();
            NetworkNamed(ConnectionOfSocket(this));
        }
    }
}

// Network events run for this socket's own connection.
void CIrcSocket::OnReceive(int error) {
    CConnectionScope scope(ConnectionOfSocket(this));
    CClassicIrcTransport::OnReceive(error);
}

void CIrcSocket::OnSend(int error) {
    CConnectionScope scope(ConnectionOfSocket(this));
    CClassicIrcTransport::OnSend(error);
}

CWnd* CIrcSocket::TimerWindow() {
    CServerConnection* conn = ConnectionOfSocket(this);
    return conn ? conn->TimerWindow() : AfxGetMainWnd();
}

const ircv3::ServerSyntax& IrcServerSyntax() { return serverConn.Syntax(); }

void CIrcSocket::PromptSecondFactor() {
    if (!m_secondFactorPending || m_identifyPending || m_accountFailed || !VerifiedTls()) return;
    if (!m_pszPassword || strchr(m_pszPassword, ' ')) {
        AfxMessageBox("Two-factor sign-in sends the password with IDENTIFY, which cannot carry spaces.");
        FailAccount();
        return;
    }
    const auto generation = TransportGeneration();
    EndAccountTimer();
    auto* connecting = CurrentConnector().GetConnectingServer();
    CChatPasswordDialog dlg(connecting ? connecting->m_pszName : GetMyPhysicalServer(), m_pszUserName, FALSE);
    dlg.m_accountAuth = m_nAuthenticationType;
    dlg.m_secondFactor = true;
    const bool accepted = theApp.DoModalDlg(&dlg) == IDOK;
    CString code = dlg.m_strPassword;
    SecureZeroMemory(dlg.m_strPassword.GetBuffer(), dlg.m_strPassword.GetLength());
    dlg.m_strPassword.ReleaseBuffer(0);
    if (generation != TransportGeneration() || !m_secondFactorPending) return;
    bool digits = code.GetLength() >= 6 && code.GetLength() <= 8;
    for (int i = 0; digits && i < code.GetLength(); ++i) digits = code[i] >= '0' && code[i] <= '9';
    if (!accepted || !digits || !m_pszPassword) { FailAccount(); return; }
    std::vector<BYTE> user, password;
    const bool converted = AppendUtf8(user, m_pszUserName) && AppendUtf8(password, m_pszPassword);
    FreePassword(m_pszPassword);
    std::string line = "IDENTIFY " + std::string(user.begin(), user.end()) + " " +
                       std::string(password.begin(), password.end()) + " " + std::string(code) + "\r\n";
    SecureZeroMemory(password.data(), password.size());
    // Write straight to verified TLS. Neither UI nor raw IRC logging sees it.
    const bool sent = converted && line.size() <= 512 && CClassicIrcTransport::QueueLine(line.c_str());
    SecureZeroMemory(line.data(), line.size());
    if (!sent) { FailAccount(); return; }
    m_identifyPending = true;
    auto* wnd = TimerWindow();
    m_accountDeadline = GetTickCount64() + 30000;
    if (!wnd || !wnd->SetTimer(ID_SASL_TIMEOUT, 1000, nullptr)) FailAccount();
}

// Only the registration server's own reply to IDENTIFY completes sign-in.
bool CIrcSocket::HandleSecondFactor(const ircv3::Message& m) {
    const auto& p = m.parameters;
    const auto is = [&](const char* s) { return _stricmp(m.command.c_str(), s) == 0; };
    if (m_accountServer.empty() || _stricmp(m.prefix.c_str(), m_accountServer.c_str()) ||
        m.tags.contains("batch") || m.tags.contains("label")) return false;
    const bool toMe = !p.empty() && !_stricmp(p[0].c_str(), m_accountNick.c_str());
    if (is("NOTICE") && toMe && p.size() == 2) {
        constexpr std::string_view identified = "You are now identified as ";
        if (std::string_view(p[1]).starts_with(identified)) {
            std::vector<BYTE> account;
            const std::string confirmed = p[1].substr(identified.size());
            if (!AppendUtf8(account, m_pszUserName) ||
                _stricmp(std::string(account.begin(), account.end()).c_str(), confirmed.c_str())) {
                FailAccount();
                return true;
            }
            m_identifyPending = m_secondFactorPending = false;
            EndAccountTimer();
            m_capabilities->second_factor_passed();
            m_confirmedAccount = confirmed;
            m_accountRegistered = true;
            // The classic client now sees the held welcome and joins as usual.
            std::string welcome = std::move(m_heldWelcome);
            m_heldWelcome.clear();
            m_replayingWelcome = true;
            ProcessMessage(welcome.data());
            m_replayingWelcome = false;
            return true;
        }
        if (std::string_view(p[1]).starts_with("FAIL IDENTIFY ")) { FailAccount(); return true; }
    }
    if ((is("FAIL") && !p.empty() && p[0] == "IDENTIFY") || (is("464") && toMe)) { FailAccount(); return true; }
    return false;
}

bool CIrcSocket::HandleAccountMessage(const ircv3::Message& m) {
    using Auth = ircv3::Capabilities::Auth;
    const auto& p = m.parameters;
    const auto is = [&](const char* s) { return _stricmp(m.command.c_str(), s) == 0; };
    if (!VerifiedTls() || m_accountFailed) { FailAccount(); return true; }
    if (m_capabilities->absorbs(m)) return true;
    if (m_replayingWelcome && is("001")) return false;
    if (m_identifyPending && HandleSecondFactor(m)) return true;
    // Onyx sends directed confirmations for post-registration changes. Its ACCOUNT
    // notification goes to peers and can therefore be absent on this socket.
    if (m_accountRegistered && !m_accountServer.empty()) {
        const bool ownServer = !_stricmp(m.prefix.c_str(), m_accountServer.c_str());
        bool transition = ownServer && is("REGISTER") && !p.empty() && !_stricmp(p[0].c_str(), "SUCCESS");
        if ((ownServer || m.prefix.empty()) && is("AUTH") && p.size() >= 2 && p[1] == "*")
            transition = true; // IRCX account or anonymous rebind completed.
        if (ownServer && is("NOTICE") && p.size() == 2 && !_stricmp(p[0].c_str(), m_accountNick.c_str())) {
            const std::string_view body(p[1]);
            transition = body.starts_with("You are now identified as ") || body == "You are now logged out" ||
                         body.starts_with("RECOVERYCODES: login ok");
        }
        if (transition) { FailAccount(); return true; }
    }
    const bool tagged = m.tags.contains("batch") || m.tags.contains("label");
    if (tagged) {
        if (!m_accountRegistered) return true;
        // Replayed or labelled replies cannot establish authority. A verified
        // owner change or capability loss can still revoke existing authority.
        const bool ownServer = !m_accountServer.empty() && !_stricmp(m.prefix.c_str(), m_accountServer.c_str());
        const auto bang = m.prefix.find('!');
        const bool self = bang != std::string::npos && m.prefix.find('@',bang + 1) != std::string::npos &&
                          !_stricmp(m.prefix.substr(0,bang).c_str(), m_accountNick.c_str());
        if ((ownServer && (is("900") || is("901"))) ||
            (self && (is("NICK") || (is("ACCOUNT") && (p.empty() || _stricmp(p[0].c_str(), m_confirmedAccount.c_str())))))) {
            // The legacy client cannot prove whether a tagged self-rename is
            // historical. Reconnect for a fresh identity before any new send.
            FailAccount();
            return true;
        }
        if (ownServer && is("CAP") && p.size() == 3 && !_stricmp(p[1].c_str(),"DEL")) {
            m_capabilities->receive(m);
            return false;
        }
        return !(is("PROP") || is("JOIN") || is("PART") || is("KICK") || is("QUIT") ||
                 is("ACCOUNT") || is("NICK") || is("MODE"));
    }
    const bool serverPrefix = !m.prefix.empty() && m.prefix.find_first_of("!@ ") == std::string::npos;
    if (is("CAP") && p.size() >= 2 && !_stricmp(p[1].c_str(), "LS") && serverPrefix && m_accountServer.empty())
        m_accountServer = m.prefix;
    const bool server = serverPrefix && (m_accountServer.empty() || !_stricmp(m_accountServer.c_str(), m.prefix.c_str()));
    const bool control = is("CAP") || is("AUTHENTICATE") || (m.command >= "900" && m.command <= "908") || is("001");
    if (control && !server && !(m.prefix.empty() && (is("CAP") || is("AUTHENTICATE")))) {
        if (!m_accountRegistered) FailAccount();
        return true;
    }
    if (is("900")) {
        std::vector<BYTE> account;
        // SASL EXTERNAL without a username takes the account the certificate maps to.
        const bool named = m_pszUserName && *m_pszUserName;
        const bool certificateAccount = !named && m_nAuthenticationType == CChatServer::authtypeSaslExternal &&
                                        p.size() >= 3 && !p[2].empty() && p[2] != "*" &&
                                        (m_confirmedAccount.empty() || !_stricmp(m_confirmedAccount.c_str(), p[2].c_str()));
        if ((m_capabilities->auth() != Auth::result && !m_accountRegistered) || p.size() < 3 ||
            (!certificateAccount && (!AppendUtf8(account, m_pszUserName) ||
                                     _stricmp(std::string(account.begin(), account.end()).c_str(), p[2].c_str())))) {
            FailAccount(); return true;
        }
        m_confirmedAccount = p[2];
        if (m_accountServer.empty()) m_accountServer = m.prefix;
        return true;
    }
    if (m_accountRegistered && !m_accountNick.empty()) {
        const auto sender = m.prefix.substr(0, m.prefix.find('!'));
        if (!_stricmp(sender.c_str(), m_accountNick.c_str()) && !p.empty()) {
            if (is("ACCOUNT") && _stricmp(p[0].c_str(), m_confirmedAccount.c_str())) { FailAccount(); return true; }
            if (is("NICK")) m_accountNick = p[0];
        }
        if (is("800") && server && p.size() >= 2 && p[1] == "1") m_bIrcXServer = TRUE;
    }
    if (is("903") && m_confirmedAccount.empty()) { FailAccount(); return true; }
    for (const auto& reply : m_capabilities->receive(m)) {
        if (!CClassicIrcTransport::QueueLine((reply + "\r\n").c_str())) { FailAccount(); return true; }
    }
    const auto auth = m_capabilities->auth();
    if (auth == Auth::failed) { FailAccount(); return true; }
    if (auth == Auth::payload) {
        if (!SendAccountProof()) { FailAccount(); return true; }
        m_capabilities->payload_sent(std::exchange(m_scramFinalAck, false));
    }
    if (is("001")) {
        if (m_accountRegistered || !server || p.empty() || p[0].empty() ||
            (auth != Auth::authenticated && auth != Auth::second_factor) || m_secondFactorPending) {
            FailAccount(); return true;
        }
        m_accountNick = p[0];
        if (auth == Auth::second_factor) {
            // Hold the welcome until the code is accepted.
            m_heldWelcome = m_lastWelcome;
            m_secondFactorPending = true;
            EndAccountTimer();
            auto* wnd = TimerWindow();
            if (m_heldWelcome.empty() || !wnd || !wnd->SetTimer(ID_SECOND_FACTOR, 10, nullptr)) FailAccount();
            return true;
        }
        m_accountRegistered = true;
        FreePassword(m_pszPassword);
        EndAccountTimer();
        return false;
    }
    if (is("CAP")) return false; // Room-policy discovery also observes the LS announcement.
    if (is("AUTH") || is("AUTHENTICATE") || is("900") || is("901") || is("903") ||
        (!m_accountRegistered && !is("PING") && !is("433"))) return true;
    return false;
}

void CIrcSocket::OnTransportReady() {
    if (UnverifiedTls()) {
        // Encrypted but not authenticated: say so and show what identifies the server.
        if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd()))
            frame->SetMessageText("Warning: the server certificate was not verified (" + TlsProtection() + "). SHA-256 " + ServerFingerprint());
    } else if (const CString protection = TlsProtection(); !protection.IsEmpty()) {
        if (auto* frame = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd()))
            frame->SetMessageText((PostQuantum() ? "Connected with post-quantum encryption: " : "Connected securely: ") + protection);
    }
    if (CChatServer::UsesSasl(m_nAuthenticationType)) {
        BeginAccountLogin(GetMyName(), GetMyRealName());
        return;
    }
	// Is this an IRCX server?
	ASSERT(GetIrcProto());
	VERIFY(GetIrcProto()->bExecuteQuery(qpIsIrcX, ctModeIsIrcX, dtMax, NULL, "", ""));
	m_bJustSentModeIsIrcX = TRUE;
    QueueLine("CAP LS 302\r\n");
	ConnectionTimerWindow()->SetTimer(ID_ISIRCXTIMEOUT, ISIRCXTIMEOUT, NULL);
}


void CIrcSocket::OnClose(int nErrorCode)
{
	CConnectionScope scope(ConnectionOfSocket(this));
	TRACE("Closing socket on error %d.\n", nErrorCode);
	
    ResetDeviceReview();
    if (m_accountFailed || (CChatServer::UsesSasl(m_nAuthenticationType) && m_accountDeadline)) {
        ChatServerDisconnect(TRUE);
        AfxMessageBox("Account sign-in failed. Check the account, credential and server SASL settings.");
        return;
    }
    if (TlsFailed()) {
        ChatServerDisconnect(TRUE);
        if (!PinMismatch().IsEmpty())
            AfxMessageBox("The server presented a different certificate than the trusted fingerprint "
                          "in its server properties, so the connection was closed.\n\nPresented SHA-256: " + PinMismatch());
        else
            AfxMessageBox("The secure IRC connection failed. Check the server address, TLS port, server certificate and client certificate.");
        return;
    }

	// Closing during connection? Then resume trying to connect to other servers.
	if (CurrentConnector().IsConnecting () && CurrentConnector().GetNumServers () > 1)
	{
		ChatServerDisconnect (FALSE, TRUE);
		theApp.ResumeConnection ();
	}
	else
	{
		// REGISB: added 11/13/97 because user would be disconnected for flooding without any notification
		// 0???				The function executed successfully.
		// WSAENETDOWN		The Windows Sockets implementation detected that the network subsystem failed.
		// WSAECONNRESET	The connection was reset by the remote side.
		// WSAECONNABORTED	The connection was aborted due to timeout or other failure.
		ChatServerDisconnect(TRUE /*bCheckRules*/);
		AfxMessageBox(IDS_CONNECTION_DROPPED);
	}
}


void CIrcProto::OnLogin()
{
	CChatService* AddToServerList(const char *);

	StopIdentD();

	if (theApp.m_dynaRules.bDaemonNeeded())
		VERIFY(theApp.m_dynaRules.bStartRulesDaemon(g_uRulesDaemonShortElapse, TRUE /*bForceReset*/));

	if (theApp.m_dynaNotifs.bDaemonNeeded())
		VERIFY(theApp.m_dynaNotifs.bStartNotifsDaemon(g_uNotifsDaemonShortElapse, TRUE /*bForceReset*/));

	AddToServerList(GetMyServer());
	theApp.m_bInSearch = FALSE;			// can now search again (in case disconnected during last search
	SetVisibility(theApp.m_flags1 & F1_USERVISIBLE);

	int iAction;
	if (theApp.m_bLoadURL)
	{
		iAction = CA_JOINROOM;
		theApp.m_bLoadURL = FALSE;	// Don't do this on a reconnect.
	}
	else
		iAction = theApp.m_iOnConnectAction;
	switch (iAction)
	{
	case CA_JOINROOM:
		ChatJoinChannel(g_enterInfo);
		break;
	case CA_ROOMLIST:
		theApp.OnChatroomList();
		break;
	}
}


bool CIrcSocket::FilterRoomTraffic(char*& szLine, std::string& locked) {
    auto message = ircv3::parse(szLine);
    const bool usesAccount = CChatServer::UsesSasl(m_nAuthenticationType);
    if (!message && usesAccount) { FailAccount(); return true; }
    if (message) {
        // Onyx can automatically issue a fresh bearer token after login.
        if (!_stricmp(message->command.c_str(), "NOTICE") && !message->parameters.empty() &&
            !_strnicmp(message->parameters.back().c_str(), "SESSIONTOKEN ", 13)) return true;
        // An open room call's signalling (its PING barrier, MEDIA failures and events).
        if (OnyxCallReceive(this, *message)) return true;
        if (usesAccount && message->command == "001" && !m_replayingWelcome) m_lastWelcome = szLine;
        if (m_servicesPending) NoteServicesReply(*message);
        if (usesAccount && HandleAccountMessage(*message)) return true;
        if (HandleModernTraffic(*message, usesAccount)) return true;
        if (!HasQueuedOutput()) m_roomPolicies->output_drained();
        const auto result=m_roomPolicies->receive(*message,VerifiedTls());
        if (HasQueuedOutput() && !m_roomPolicies->queued_allowed()) {FailWrite(WSAEACCES); return true;}
        for (const auto& command:result.send) {
            // Signed-in connections end the negotiation after SASL, guests
            // after their capability request is answered.
            if ((usesAccount || m_guestCapPending) && command == "CAP END") continue;
            if (!CClassicIrcTransport::QueueLine((command+"\r\n").c_str())) return true;
        }
        if (!m_heldHistory.empty()) ReleaseHistory();
        // Once the room is confirmed open, the lock notice no longer applies.
        if (s_policyStatusShown)
            if (CChatDoc* doc = GetChatDoc())
                if (m_roomPolicies->allows((const char*) doc->m_proto->m_strChannel)) {
                    s_policyStatusShown = false;
                    if (auto* frame=DYNAMIC_DOWNCAST(CFrameWnd,AfxGetMainWnd())) frame->SetMessageText(AFX_IDS_IDLEMESSAGE);
                }
#ifdef COMIC_CHAT_NATIVE_GROUP_ACCEPTANCE
        if (message->command == "001" && AttachNativeReview(AfxGetMainWnd())) {
            const auto host=[](void* owner, uint32_t gen, cc_group_operation op,const char* room,const char* wire,size_t size){
                return static_cast<CIrcSocket*>(owner)->GroupOperation(gen,op,room,wire,size);
            };
            cc_review_group_attach(m_nativeReview,host,m_accountNick.c_str(),getenv("COMIC_CHAT_MFC_TEST_BACKUPS"));
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
            cc_review_enable_poses(m_nativeReview,[](void* ptr,uint32_t generation,const char* room,int avatar,int face,
                                                     int torso,unsigned* pixels,size_t count)->int {
                auto* owner=static_cast<CIrcSocket*>(ptr);
                constexpr int admitted=group_authenticated|group_capable|group_required;
                if (owner->GroupOperation(generation,group_state,room,nullptr,0)!=admitted) return 0;
                return classic_pose::draw(avatar,face,torso,pixels,count);
            });
#ifdef COMIC_CHAT_NATIVE_VIEWPORT_ACCEPTANCE
            cc_review_enable_balloon_view(m_nativeReview,[](void* ptr,uint32_t generation,const char* room,
                                            const char* utf8,size_t length,unsigned* pixels,size_t count)->int {
                auto* owner=static_cast<CIrcSocket*>(ptr);
                constexpr int admitted=group_authenticated|group_capable|group_required;
                if (!utf8 || !pixels || !length || length>192 ||
                    owner->GroupOperation(generation,group_state,room,nullptr,0)!=admitted) return 0;
                return classic_private_balloon::draw({utf8,length},220,classic_private_balloon::width/2,{pixels,count});
            });
#ifdef COMIC_CHAT_NATIVE_NAVIGATION_ACCEPTANCE
            cc_review_enable_page_navigation(m_nativeReview,[](void* ptr,uint32_t generation,const char* room,
                                       const char* utf8,size_t length,unsigned page,unsigned* pixels,
                                       size_t count,unsigned* pages)->int {
                auto* owner=static_cast<CIrcSocket*>(ptr);
                constexpr int admitted=group_authenticated|group_capable|group_required;
                if (!utf8 || !pixels || !pages || !length || length>classic_private_balloon::maxContinuationBytes ||
                    owner->GroupOperation(generation,group_state,room,nullptr,0)!=admitted) return 0;
                return classic_private_balloon::drawContinuationPage({utf8,length},page,185,
                                                 classic_private_balloon::width/2,{pixels,count},*pages);
            });
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
            cc_review_enable_pair_view(m_nativeReview,[](void* ptr,uint32_t generation,const char* room,
                                       const cc_pair_speech* first,const cc_pair_speech* second,
                                       unsigned* pixels,size_t count)->int {
                auto* owner=static_cast<CIrcSocket*>(ptr);
                constexpr int admitted=group_authenticated|group_capable|group_required;
                if (!first || !second || !first->text || !second->text || !pixels ||
                    owner->GroupOperation(generation,group_state,room,nullptr,0)!=admitted) return 0;
                using classic_private_pair_panel::Speech;
                return classic_private_pair_panel::draw(
                    Speech{first->avatar,first->face,first->torso,{first->text,first->length}},
                    Speech{second->avatar,second->face,second->torso,{second->text,second->length}},
                    {reinterpret_cast<std::uint32_t*>(pixels),count});
            });
#endif
#endif
#endif
        }
#endif
#ifdef COMIC_CHAT_NATIVE_DEVICE_REVIEW
        if (m_nativeReview && CanReviewDevices()) {
            cc_review_receive(m_nativeReview,szLine,strlen(szLine),m_accountNick.c_str());
            if(message->prefix==m_accountServer && !_stricmp(message->command.c_str(),"NOTICE") &&
               message->parameters.size()==2 && message->parameters[0]==m_accountNick &&
               message->parameters[1].starts_with("E2EEKEY ")) return true;
        }
#endif
        if (result.consumed || ((usesAccount || !_stricmp(message->command.c_str(), "PROP")) &&
            (message->tags.contains("batch") || message->tags.contains("label")))) return true;
        if ((message->command=="E2EEGROUP" || message->command=="E2EE.COMMIT" || message->command=="E2EE.WELCOME" || message->command=="E2EE.KEYPACKAGE") && m_roomPolicies->active()) return true;
        const auto is=[&](const char* name){return !_stricmp(message->command.c_str(),name);};
        const bool privateTarget=!message->parameters.empty() && m_roomPolicies->redact_content(message->parameters[0]);
        if(privateTarget && (is("DATA") || is("WHISPER") || is("TAGMSG") || is("EDIT") || is("EDITMSG") ||
             is("REDACT") || is("REACT") || is("CPRIVMSG") || is("CNOTICE"))) return true;
        if ((is("PRIVMSG") || is("NOTICE")) && (privateTarget || ircv3::encrypted_room_message(*message))) {
            locked=":"+message->prefix+" "+message->command+" "+message->parameters[0]+" :[Encrypted room message]\r\n";
            if (locked.size()>size_t(m_nMaxMsgLength)) return true;
            szLine=locked.data();
        } else if (szLine[0]=='@') {
            // Legacy renderers take the traditional IRC line after validated tags.
            if (auto* space=strchr(szLine,' ')) szLine=space+1;
        }
    }
    return false;
}

void CIrcSocket::ProcessMessage(char *szLine) {
    // The time of this line is only good while it is handled.
    struct LineScope { ~LineScope() { EndCurrentLine(); } } lineScope;
    std::string locked;
    if (FilterRoomTraffic(szLine,locked)) return;
    if (FloodBlocked(szLine)) return;
    // Scripts see the line first, so a ^ handler can hide it; what they say
    // about it goes out once the client has shown it.
    struct ScriptScope { ~ScriptScope() { ScriptsLineDone(); } } scriptScope;
    if (ScriptsIncoming(szLine) && !strstr(szLine, " :\001VERSION\001")) return;  // as in mIRC

	IRCPARSE	parse;
	CIrcPrint	ircPrint;
	CString		strLine;

#ifdef IRCLOG    // creates IRC message log **ONLY FOR LOCAL DEBUGGING**
	if (!theApp.m_fileIn) {
		static FILE *fp = NULL;
		if (!fp)
			fp = fopen("irc.txt", "w");
		if (fp) {
			fprintf(fp, "%s\n", szLine);
			fflush(fp);
		}
	}
#endif IRCLOG

	ParseIt(szLine, &parse);
	if (parse.nArgs <= 0) {
		ASSERT(0);
		ParseIt(szLine, &parse);
	}
	if (parse.nArgs <= 0) {
		ASSERT(0);		// should never happen?
		return;
	}

	if (0 == parse.uCode)
	{
		// A real command
		HandleCommand(strLine, szLine, &parse, &ircPrint);
	}
	else
	{
		// Result or Error Code
		if (bIsErrorCode(parse.uCode))
			HandleErrorCode(szLine, &parse, &ircPrint);
		else
			HandleResultCode(strLine, szLine, &parse, &ircPrint);
	}

	AddToStatus(ircPrint, szLine);

	FreeParse(&parse);
}


void CIrcSocket::HandleCommand(CString& strLine, char *szLine, PIRCPARSE pParse, CIrcPrint *pIrcPrint)
{
	ASSERT(pParse);
	ASSERT(pIrcPrint);

	SHORT	nCmd = NGetCmd(pParse->args[0]);
	if (-1 == nCmd)
	{
		ASSERT(FALSE);
		// Unknown IRC/X command
		return;
	}

	ASSERT(nCmd < cmdidMax);

	switch (nCmd)
	{
		default:
		{
			#ifdef DEBUG
				TRACE("Unexpected command: sender nick = %s, mach = %s, user = %s, command = %s, last string = %s\n", 
				pParse->nick ? pParse->nick : "", 
				pParse->machine ? pParse->machine : "", 
				pParse->user ? pParse->user : "", 
				pParse->args[0] ? pParse->args[0] : "",
				pParse->lastString ? pParse->lastString : "");
				ASSERT(FALSE);
			#endif // DEBUG
			break;
		}

		case cmdidReply:
		case cmdidRequest:
		{
			#ifdef DEBUG
				TRACE("Untreated command: sender nick = %s, mach = %s, user = %s, command = %s, last string = %s\n", 
				pParse->nick ? pParse->nick : "", 
				pParse->machine ? pParse->machine : "", 
				pParse->user ? pParse->user : "", 
				pParse->args[0] ? pParse->args[0] : "",
				pParse->lastString ? pParse->lastString : "");
			#endif // DEBUG
			break;
		}

		case cmdidAuth:
		{
			// We are in the middle of an authentication
			TRACE("Got an AUTH!\n");
			if (pParse->nArgs >= 3)
			{
				pIrcPrint->SetFormat(PT_NONE);	// don't want to display these in the Status Window
				if ('S' == pParse->args[2][0])
				{
					// AUTH NTLM S :blob...
					if (E_ABORT == HrGenerateAndSendAuthMsg(pParse->lastString, pParse->args[1]))
						// User cancelled the authentication with the current package.
						// Let's try the next one...
						HrIrcXLogin(TRUE /*bForceNextPackage*/);
				}
				else
				{
					// AUTH NTLM * REGISB@REDMOND 0
					ASSERT(!stricmp("*", pParse->args[2]));
					// We're finally authenticated
					m_bRegistered = TRUE;
					// This finalizes the login
					HRESULT hr = HrIrcLogin(TRUE, (CHAR*) GetMyName(), NULL /*szUserName*/, NULL /*szRealName*/, NULL /*szPassword*/, FALSE);
					ASSERT(NOERROR == hr);
				}
			}
			break;
		}

		case cmdidClone:
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 1, TRUE);
			break;
		}

		case cmdidCreate:
		{
			if (pParse->nArgs >= 3)
			{
				if (bProcessAddChannel(pParse->args[1], NewDefaultProto(NULL), &g_nCXKeepServer, &g_bCXPrompt))
				{
					ASSERT(currentRoom);
					strCurrentChannelTopic = "";
					dwCurrentChannelMode = 0;
					dwCurrentUserLimit = 0;

					CCQuery* pQuery = new CCQuery(qpInitialNames, ctNames, dtMax, NULL, strCurrentChannel, "", FALSE /*bCreatePrUserMatch*/);

					if (pQuery)
						m_queries.bAddQuery(pQuery);

					pQuery = new CCQuery(qpInitialTopic, ctTopic, dtMax, NULL, strCurrentChannel, "", FALSE /*bCreatePrUserMatch*/);

					if (pQuery)
						m_queries.bAddQuery(pQuery);

					ASSERT(GetIrcProto());
					VERIFY(GetIrcProto()->bExecuteQuery(qpInitialMode, ctGetChannelMode, dtMax, NULL, pParse->args[1], ""));
					VERIFY(GetIrcProto()->bExecuteQuery(qpInitialWho, ctWho, dtMax, NULL, pParse->args[1], ""));

					if (m_bIrcXServer)
						VERIFY(GetIrcProto()->bExecuteQuery(qpJoinBackUrl, ctPropGet, dtMax, NULL, pParse->args[1], ""));
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			break;
		}

		case cmdidData:
		{
			TRACE("Got a Data message! (snick = %s, mach = %s, user = %s)\n", pParse->nick, pParse->machine, pParse->user);

			pIrcPrint->SetFormat(PT_NONE);
			// CCUDI1 = Comic Chat User Display Info version 1
			if (pParse->lastString && 
				pParse->lastString[0] == '#' && 
				pParse->nArgs >= 3 && 
				!strcmp(pParse->args[2], CCUDI1) && 
				*pParse->nick && 
				*pParse->user)
			{
				CChatDoc*	doc = NULL;
				BYTE		msgType;

				if (CHANNELPREFIX(pParse->args[1][0]))
				{
					doc = LookupDoc(pParse->args[1]);
					msgType = MT_CHANNELSEND | MT_DATA;
				}
				else
					msgType = MT_PRIVATEMSG | MT_DATA;

				if ((msgType & MT_PRIVATEMSG) || doc)
				{
					CString strID;

					if (*pParse->machine)
						strID.Format("%s@%s", pParse->user, pParse->machine);

					// interpret "# Appears as" message as being sent to all rooms they are a member of
					if (!doc && strncmp(((LPCTSTR)pParse->lastString)+1, APPEARSPREFIX, g_nAppearsAsLen) == 0)
					{
						POSITION pos = g_docs.GetHeadPosition();
						while (pos)
						{
							doc = (CChatDoc*) g_docs.GetNext(pos);
							CUserInfo *pui = LookupPui(pParse->nick, doc);
							if (pui && !pui->IsDeparted())
								OnDataMsg(doc, pParse->nick, strID, pParse->lastString, msgType);
						}
					}
					else
						OnDataMsg(doc, pParse->nick, strID, pParse->lastString, msgType);
				}
			}
			break;
		}

		case cmdidError:
		{
			if (pParse->lastString) {
				CSInString(&pParse->lastString);
				// Only show this if we are not in a multi-server connect.
				if (!CurrentConnector().IsConnecting () || !CurrentConnector().GetNumServers () == 1)
				{
					if (strstr(pParse->lastString, "No IRC clients"))
						AfxMessageBox(IDS_MICONLY);
					else
						AfxMessageBox(pParse->lastString);	// print the message verbatim (localization problem!!!)
					AfxGetMainWnd()->PostMessage(WM_COMMAND, ID_FILE_NEW, 0);
				}
				else
					if (m_bJustSentModeIsIrcX)
					{
						pIrcPrint->SetFormat(PT_NONE);
						HrModeIsIrcXFailure();
					}
			}
			break;
		}

		case cmdidInvite:
		{
			if (pParse->lastString) {
				CSInPlace(pParse->user);  // necessary ?
				CString ident(pParse->user);
				ident += "@";
				ident += pParse->machine;
				OnInvite(pParse->nick, ident, pParse->lastString);
				pIrcPrint->SetFormat(PT_NONE);	// handled via popup
			}
			break;
		}

		case cmdidJoin:
		{
			TRACE("Got a JOIN!\n");
			// Modern IRC servers (RFC 2812, e.g. Libera) send "JOIN #channel"
			// with the channel as an ordinary argument rather than a ":"-prefixed
			// trailing parameter, so the parser leaves lastString NULL and puts the
			// channel in args[1].  Recover it so the rest of the handler works.
			if (!pParse->lastString && pParse->nArgs >= 2 && pParse->args[1])
				pParse->lastString = strdup(pParse->args[1]);
			ASSERT(pParse->lastString);

			CSInPlace(pParse->user);
			CString strIdent(pParse->user);
			strIdent += "@";
			strIdent += pParse->machine;

			if (stricmp(pParse->nick, GetMyNickName()))
			{				// Don't send or register self
				enumActions	rgaIDs[2] = { (enumActions) 1, aHighlightMessage };
				CDocument*	pDoc = LookupDoc(pParse->lastString);
				if (pDoc)	// else we just left this channel
				{
					theApp.m_dynaRules.bMatchAndApplyRules(eOnJoin, (enumActions*) rgaIDs, NULL, CString(GetMyServer()), CString(pParse->nick)+"!"+strIdent, CString(pParse->lastString), CString(""));
					char cHighlightType = -1;
					if (theApp.m_dynaRules.GetFlags() & g_wHighlight)
						cHighlightType = theApp.m_dynaRules.GetFlags() >> 8;
					AddAndExecute(new JoinEntry(new CUserInfo(pParse->nick, strIdent), FALSE, cHighlightType), pDoc);
					theApp.m_dynaRules.bMatchAndApplyRules(eOnJoin, NULL, (enumActions*) rgaIDs, CString(GetMyServer()), CString(pParse->nick)+"!"+strIdent, CString(pParse->lastString), CString(""));
				}
			}
			else
			{
				// REGISB 11/18/97 added if statement for Fix 4449
				if (bProcessAddChannel(pParse->lastString, NewDefaultProto(NULL), &g_nCXKeepServer, &g_bCXPrompt))
				{
					ASSERT(currentRoom);
					strCurrentChannelTopic = "";
					dwCurrentChannelMode = 0;
					dwCurrentUserLimit = 0;

					// REGISB added 11/07/97
					if (!theApp.m_nMyIdentLength)
					{
						theApp.m_nMyIdentLength = strIdent.GetLength() + 2; // + 2 for the ! and ~ signs 
						SetMyIdent(strIdent);
					}

					CCQuery* pQuery = new CCQuery(qpInitialNames, ctNames, dtMax, NULL, strCurrentChannel, "", FALSE /*bCreatePrUserMatch*/);

					if (pQuery)
						m_queries.bAddQuery(pQuery);

					pQuery = new CCQuery(qpInitialTopic, ctTopic, dtMax, NULL, strCurrentChannel, "", FALSE /*bCreatePrUserMatch*/);

					if (pQuery)
						m_queries.bAddQuery(pQuery);

					ASSERT(GetIrcProto());
					VERIFY(GetIrcProto()->bExecuteQuery(qpInitialMode, ctGetChannelMode, dtMax, NULL, pParse->lastString, ""));
					VERIFY(GetIrcProto()->bExecuteQuery(qpInitialWho, ctWho, dtMax, NULL, pParse->lastString, ""));

					if (m_bIrcXServer)
						VERIFY(GetIrcProto()->bExecuteQuery(qpJoinBackUrl, ctPropGet, dtMax, NULL, pParse->lastString, ""));
				}
			}
			pIrcPrint->SetFormat(PT_NONE);
			break;
		}

		case cmdidKick:
		{
			if (pParse->lastString && pParse->nArgs >= 3)
			{
				CChatDoc*	pDoc = LookupDoc(pParse->args[1]);
				CSInString(&pParse->lastString, pParse->args[1], pDoc);
				OnKick(pDoc, pParse->nick, pParse->args[2], pParse->lastString);
			}
			pIrcPrint->SetFormat(PT_NONE);		   // kicks only appear in channel window
			break;
		}
		
		case cmdidKnock:
		{
			pIrcPrint->SetFormat(PT_WHOLESTRING, szLine, ui::Tone::Text, 0, TRUE);
			break;
		}

		case cmdidMode:
		{
			if (pParse->nArgs >= 3)	// Channel mode change
			{
				const char *szFlags, *szArg2 = "", *szArg3 = "";
				
				szFlags = pParse->args[2];
				if (pParse->nArgs >= 4)
					szArg2 = pParse->args[3];
				if (pParse->nArgs >= 5)
					szArg3 = pParse->args[4];

				CChatDoc *doc = LookupDoc(pParse->args[1]);
				if (doc)
					ParseChannelMode(doc, *m_syntax, ModeChanges(*m_syntax, szLine, 1), NULL);

				// Get oldest queued ctSetChannelMode query object
				POSITION		pos;
				CCQuery*		pQuery = m_queries.FindQuery(ctSetChannelMode, &pos);
				char*			szTmp;
				static MODECACH	mcLost = { NULL, NULL, MC_NONE };

				if (pQuery)
				{
					switch (pQuery->GetQueryPurpose())
					{
					case qpComSetChannelMode:
						ASSERT(pos);
						ASSERT(0 == stricmp(pQuery->GetChannelName(), pParse->args[1]));
						m_queries.FreeRemoveAt(pos);
						pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 1, TRUE);
						if (NULL != (szTmp = (char *)strstr(szFlags, "-o")) || NULL != (char *)strstr(szFlags, "-q"))
						{
							ZeroMemory((PVOID) &mcLost, sizeof(MODECACH));
							strncpy(mcLost.szChannelName, pParse->args[1], MAX_TOKEN-1);
							strncpy(mcLost.szNickname, szArg2, MAX_NICK-1);
							mcLost.byteStatus = szTmp ? MC_HOSTLOST : MC_OWNERLOST;
						}
						else
							mcLost.byteStatus = MC_NONE;
						break;
					default:
						ASSERT(FALSE);
					}
				}
				else
				{
					if (MC_NONE != mcLost.byteStatus && 
						!strcmp(mcLost.szChannelName, pParse->args[1]) && 
						!strcmp(mcLost.szNickname, szArg2))
					{
						if ((MC_HOSTLOST == mcLost.byteStatus && strstr(szFlags, "+q")) ||
							(MC_OWNERLOST == mcLost.byteStatus && strstr(szFlags, "+o")) ||
							(MC_OWNERLOST == mcLost.byteStatus && strstr(szFlags, "-o")))
							pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 1, TRUE);
						else
							pIrcPrint->SetFormat(PT_NONE);

						mcLost.byteStatus = MC_NONE;
					}
					else
						pIrcPrint->SetFormat(PT_NONE);
				}
			}
			else
				if (pParse->nArgs == 2)	// User mode change
				{
					// Our visibility could change for example
					if (0 == stricmp(pParse->args[1], GetMyNickName()))
					{
						// User mode change is for us
		
						// Get oldest queued ctSetUserMode query object
						POSITION	pos;
						CCQuery*	pQuery = m_queries.FindQuery(ctSetUserMode, &pos);
						BOOL		bDisplay = TRUE;

						if (pQuery)
						{
							ASSERT(pos);
							switch (pQuery->GetQueryPurpose())
							{
								case qpSetInvisible:
								case qpSetVisible:
								case qpComSetUserMode:
								{
									// REGISB this code should be turned into a generic function like ApplyIRCToOurUserMode
									// of MsChatPr if we decide to treat all user modes: a i s w o
									ASSERT(0 == pQuery->GetNicknameMask().CompareNoCase(GetMyNickName()));
									BOOL	bSet, bInvisibility = FALSE, bRemoveCell = (qpComSetUserMode == pQuery->GetQueryPurpose());
									LPTSTR	szModes = pParse->lastString; 
									ASSERT(szModes);
									while (*szModes)
									{
										switch (*szModes)
										{
											case '-':
												bSet = FALSE;
												break;
											case '+':
												bSet = TRUE;
												break;
											case 'i':
												theApp.m_flags1 = bSet ? (theApp.m_flags1 & ~F1_USERVISIBLE) : (theApp.m_flags1 | F1_USERVISIBLE);
												if (qpComSetUserMode != pQuery->GetQueryPurpose())
													bDisplay = FALSE;
												bRemoveCell = TRUE;
												break;
										}
										szModes++;
									}
									if (bRemoveCell)
										m_queries.FreeRemoveAt(pos);
									break;
								}
								default:
									ASSERT(FALSE);
							}
						}
						if (bDisplay)
							pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 1, TRUE);
						else
							pIrcPrint->SetFormat(PT_NONE);
					}
				}
			break;
		}

		case cmdidNick:
		{
			pIrcPrint->SetFormat(PT_NONE);
			if (pParse->lastString)
			{
				BOOL		bSetName = FALSE, bDisplayNewNickInStatusWnd;
				POSITION	pos;

				// Is our own nickname changing?
				bDisplayNewNickInStatusWnd = (0 == strcmp(pParse->nick, GetMyNickName()));

				pos = g_docs.GetHeadPosition();
				while (pos)
				{
					CChatDoc *doc = (CChatDoc*) g_docs.GetNext(pos);
					if (doc->m_proto->GetConnectionStatus() == CX_INCHANNEL)
					{
						CUserInfo *pui = LookupPui(pParse->nick, doc);
						if (pui && !pui->IsDeparted())
						{
							AddAndExecute(new NickEntry(pParse->nick, pParse->lastString), doc);
							bSetName = TRUE;
						}
					}
				}

				// Our own name, when no room picked the change up. Another
				// member's change must never rename us.
				if (!bSetName && bDisplayNewNickInStatusWnd)
					SetMyNameNick(pParse->lastString);

				if (bDisplayNewNickInStatusWnd)
				{
					strLine.Format(IDS_NOWKNOWNAS, GetMyScreenName());
					pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Info, 0, TRUE);
				}
			}
			break;
		}

		case cmdidNotice:
		case cmdidPrivMsg:
		{
			pIrcPrint->SetFormat(PT_NONE);    // don't print these in status window

			TRACE("Got a PrivMsg! (snick = %s, mach = %s, user = %s)\n", pParse->nick, pParse->machine, pParse->user);

			if (pParse->lastString && pParse->nArgs >= 2)
				if (*pParse->nick && *pParse->user)
				{
					CChatDoc	*doc = NULL;
					BYTE		msgType;

					msgType = (cmdidPrivMsg == nCmd) ? MT_PRVMSG : MT_NOTICE;

					// STATUSMSG: "PRIVMSG @#room" reaches the room's operators
					// and still belongs in the room. IRCX names keep their %.
					if (!m_bIrcXServer && pParse->args[1])
					{
						const std::string_view statusTarget(pParse->args[1]);
						const std::string_view statusRoom = Syntax().status_target(statusTarget);
						if (statusRoom.size() != statusTarget.size())
							memmove(pParse->args[1], statusRoom.data(), statusRoom.size() + 1);
					}

					if (CHANNELPREFIX(pParse->args[1][0]))
					{
						doc = LookupDoc(pParse->args[1]);
						msgType |= MT_CHANNELSEND;
					}
					else
						msgType |= MT_PRIVATEMSG;

					if ((msgType & MT_PRIVATEMSG) || doc)
					{
						CString strID;
						if (*pParse->user && *pParse->machine)
							strID.Format("%s@%s", pParse->user, pParse->machine);

						// interpret "# Appears as" message as being sent to all rooms they are a member of
						if (!doc && pParse->lastString[0] == '#' && strncmp(((LPCTSTR)pParse->lastString)+1, APPEARSPREFIX, g_nAppearsAsLen) == 0)
						{
							POSITION pos = g_docs.GetHeadPosition();
							while (pos)
							{
								doc = (CChatDoc *)g_docs.GetNext(pos);
								CUserInfo *pui = LookupPui(pParse->nick, doc);
								if (pui && !pui->IsDeparted())
									OnTextMsg(doc, pParse->nick, strID, pParse->lastString, msgType);
							}
						}
						else
						{
							CSInString(&pParse->lastString, pParse->args[1], doc);
							OnTextMsg(doc, pParse->nick, strID, pParse->lastString, msgType);
						}
					}
				}
				else
					if (!*pParse->user)		// from the server itself
						pIrcPrint->SetFormat(PT_LASTSTRING, szLine, ui::Tone::Notice);
			break;
		}

		case cmdidPart:
		{
			TRACE("Got a PART!\n");
			CChatDoc *pDoc = LookupDoc(pParse->args[1]);
			if ((stricmp(pParse->nick, GetMyNickName()) == 0))
			{
				GotPartChannel(pDoc);
				theApp.m_pExitingDoc = NULL;
			}
			else 
				if (pDoc)
				{
					enumActions	rgaIDs[2] = { (enumActions) 1, aHighlightMessage };
					CString		strIdent = CString(pParse->nick)+"!"+pParse->user+"@"+pParse->machine;

					theApp.m_dynaRules.bMatchAndApplyRules(eOnLeave, (enumActions*) rgaIDs, NULL, CString(GetMyServer()), strIdent, CString(pParse->args[1]), CString(""));
					char cHighlightType = -1;
					if (theApp.m_dynaRules.GetFlags() & g_wHighlight)
						cHighlightType = theApp.m_dynaRules.GetFlags() >> 8;
					AddAndExecute(new PartEntry(pParse->nick, cHighlightType), pDoc);
					theApp.m_dynaRules.bMatchAndApplyRules(eOnLeave, NULL, (enumActions*) rgaIDs, CString(GetMyServer()), strIdent, CString(pParse->args[1]), CString(""));
				}
			pIrcPrint->SetFormat(PT_NONE);
			break;
		}

		case cmdidPing:
		{
			sprintf(GetOutBuff(), "PONG :%s\r\n", pParse->lastString ? pParse->lastString : "");
			TRACE("Sending IRC PONG\n");
			QueueLine(GetOutBuff());
			pIrcPrint->SetFormat(PT_NONE);
			break;
		}

		case cmdidPong:
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 1, TRUE);
			break;
		}

		case cmdidProp:
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 2);		// may be overridden
			if (pParse->nArgs == 3 && pParse->lastString)
			{
				if (CHANNELPREFIX(pParse->args[1][0]))
				{
					CChatDoc* doc = LookupDoc(pParse->args[1]);
					// Also verify that it's an IRCX channel
					if (doc != NULL && doc->m_proto->IsIRCX ())
					{
						// Look for the CLIENT property being set, and handle it.
						if (!lstrcmp (pParse->args[2], "CLIENT"))
						{
							// Get oldest queued ctPropSet query object
							POSITION	pos;
							CCQuery*	pQuery = m_queries.FindQuery(ctPropSet, &pos);
							
							if (pQuery && pQuery->GetQueryPurpose() == qpSetClient)
							{
								ASSERT(pos);
								ASSERT(0 == stricmp(pQuery->GetChannelName(), pParse->args[1]));
								m_queries.FreeRemoveAt(pos);
								pIrcPrint->SetFormat(PT_NONE);
							}

							((CIrcProto *)doc->m_proto)->HandleClientDataChange (pParse->lastString);
						}
						if (!lstrcmp (pParse->args[2], "TOPIC"))
						{
							// Channel topic changed via PROP command
							CSInString(&pParse->lastString, pParse->args[1], doc);
							if (doc->m_proto->m_prgdwTopicFormatting)
								doc->m_proto->m_prgdwTopicFormatting->RemoveAll();
							else
								doc->m_proto->m_prgdwTopicFormatting = new CDWordArray;
							doc->m_proto->m_strTopic = SzControlLess(pParse->lastString, doc->m_proto->m_prgdwTopicFormatting);
						}
					}
				}
			}
			break;
		}

		case cmdidKilled:
		{
			// user successfully killed another one
			pIrcPrint->SetFormat(PT_WHOLESTRING, szLine, ui::Tone::Info, 0, TRUE);
			break;
		}

		case cmdidKill:
		case cmdidQuit:		// collapse w/ PART? 
		{
			LPCTSTR		szQuittingNick = (nCmd == cmdidQuit) ? pParse->nick : pParse->args[1];
			POSITION	pos = g_docs.GetHeadPosition();

			while (pos)
			{
				CChatDoc *pDoc = (CChatDoc*) g_docs.GetNext(pos);
				if (pDoc->GetConnectionStatus() != CX_INCHANNEL)
					break;
				CUserInfo *pui = LookupPui(szQuittingNick, pDoc);
				if (pui && !pui->IsDeparted())
					AddAndExecute(new PartEntry(szQuittingNick), pDoc);
			}
			pIrcPrint->SetFormat(PT_NONE);	// let's not display QUIT or KILL messages in the Status Window
			break;
		}

		case cmdidTopic:
		{
			if (pParse->nArgs >= 2 && pParse->lastString)
			{
				CString		strCtrlLessTopic;
				CDWordArray	rgdwFormattingTmp;
				CChatDoc*	pDoc = LookupDoc(pParse->args[1]);

				CSInString(&pParse->lastString, pParse->args[1], pDoc);

				strCtrlLessTopic = SzControlLess(pParse->lastString, &rgdwFormattingTmp);

				if (pDoc)
				{
					if (pDoc->m_proto->m_prgdwTopicFormatting)
						FreeAndNullFormatting(&pDoc->m_proto->m_prgdwTopicFormatting);

					pDoc->m_proto->m_prgdwTopicFormatting = CopyFormatting(&rgdwFormattingTmp);
					pDoc->m_proto->m_strTopic = strCtrlLessTopic;
				}

				// Get oldest queued ctTopic query object
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctTopic, &pos);

				if (pQuery)
				{
					ASSERT(pos);
					switch (pQuery->GetQueryPurpose())
					{
						case qpSetTopic:
							ASSERT(0 == strcmp(pParse->args[1], pQuery->GetChannelName()));
							break;
						default:
							ASSERT(FALSE);
					}
					m_queries.FreeRemoveAt(pos);
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
				{
					strLine = CString(pParse->args[1]) + " :" + strCtrlLessTopic;
					PushFormattingOffsets(&rgdwFormattingTmp, strlen(pParse->args[1]) + 2);
					pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Info, 0, TRUE);
					AddToStatus(*pIrcPrint, strLine, &rgdwFormattingTmp);
					pIrcPrint->SetFormat(PT_NONE);			// Don't display this a second time
				}

				rgdwFormattingTmp.RemoveAll();
			}
			break;
		}

		case cmdidWhisper:
		{
			CChatDoc *doc = LookupDoc(pParse->args[1]);
			if (doc && *pParse->nick) {
				CPtrArray talkTos;
				// compute talktos array, just in case message isn't cooked...
				void GetTalkTos(CChatDoc *doc, CPtrArray *talkTos, char *str);
				GetTalkTos(doc, &talkTos, pParse->args[2]);
				CSInString(&pParse->lastString, pParse->args[1], doc);
				OnTextMsg(doc, pParse->nick, "X", pParse->lastString, MT_PRIVATEMSG | MT_WHISPER, &talkTos); // for now, treated similarly to Private Message
			}
			break;
		}
	}
}


void CIrcSocket::HandleResultCode(CString &strLine, char *szLine, PIRCPARSE pParse, CIrcPrint *pIrcPrint)
{
	static CRoom	*sRoom;
	static BOOL		sbAddIt;

	ASSERT(pParse);
	ASSERT(pIrcPrint);
	ASSERT(pParse->uCode);

	switch (pParse->uCode)
	{
		default:
		{
			#ifdef DEBUG
				TRACE("Untreated reply: sender nick = %s, mach = %s, user = %s, reply = %s, last string = %s\n", 
				pParse->nick ? pParse->nick : "", 
				pParse->machine ? pParse->machine : "", 
				pParse->user ? pParse->user : "", 
				pParse->args[0] ? pParse->args[0] : "",
				pParse->lastString ? pParse->lastString : "");
			#endif // DEBUG
			break;
		}

		case RPL_WELCOME:		// 001
		{
			// Woohoo! We're in!
			theApp.CompleteConnection ();

			if (pParse->nArgs >= 2)				// We're logged in!  Join channel or show room list, or do nothing
				SetMyNameNick(pParse->args[1]);	// It's what the server thinks..
			pIrcPrint->SetFormat(PT_LASTSTRING, szLine, ui::Tone::Accent);
			AddToStatus(*pIrcPrint, szLine);		// We need to do this before OnLogin displays the RoomList dialog box
			pIrcPrint->SetFormat(PT_NONE);		// Don't display this a second time

			GetIrcProto()->SetConnectionStatus(CX_NOCHANNEL);
			theApp.m_dynaRules.bMatchAndApplyRules(eOnConnect, NULL, NULL, CString(GetMyServer()), CString(pParse->args[1]), CString(""), CString(""));
			if (GetIrcProto()->GetConnectionStatus() != CX_DISCONNECTED)	// rules might have disconnected us
			{
				CCQuery* pQuery = new CCQuery(qpInitialLUsersMOTD, ctLUsersMOTD, dtMax, NULL, "", "", FALSE /*bCreatePrUserMatch*/);
				if (pQuery)
					m_queries.bAddQuery(pQuery);

				// With services sign-in, rooms wait for the services' answer.
				if (!StartServicesLogin())
					GetIrcProto()->OnLogin();
			}
			break;
		}

		case RPL_YOURHOST:		// 002
		case RPL_CREATED:		// 003
		{
			pIrcPrint->SetFormat(PT_LASTSTRING, szLine, ui::Tone::Accent);
			break;
		}

		case RPL_MYINFO:		// 004
		case RPL_FOOFORNOW:		// 005
		{
			if (pParse->uCode == RPL_FOOFORNOW) NoteIsupport(szLine);
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Accent, 3, TRUE);
			break;
		}

		case RPL_TRACELINK:		// 200
		case RPL_TRACECONNECTING://201
		case RPL_TRACEHANDSHAKE:// 202
		case RPL_TRACEUNKNOWN:	// 203
		case RPL_TRACEOPERATOR:	// 204
		case RPL_TRACEUSER:		// 205
		case RPL_TRACESERVER:	// 206
		case RPL_TRACENEWTYPE:	// 208
		case RPL_TRACELOG:		// 261

		case RPL_STATSLINKINFO:	// 211
		case RPL_STATSCOMMANDS:	// 212
		case RPL_STATSCLINE:	// 213
		case RPL_STATSNLINE:	// 214
		case RPL_STATSILINE:	// 215
		case RPL_STATSKLINE:	// 216
		case RPL_STATSYLINE:	// 218
		case RPL_ENDOFSTATS:	// 219
		case RPL_STATSLLINE:	// 241
		case RPL_STATSUPTIME:	// 242
		case RPL_STATSOLINE:	// 243
		case RPL_STATSHLINE:	// 244

		case RPL_ADMINME:		// 256
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3, RPL_ENDOFSTATS == pParse->uCode);
			break;
		}

		case RPL_ADMINLOC1:		// 257
		case RPL_ADMINLOC2:		// 258
		case RPL_ADMINEMAIL:	// 259
		{
			pIrcPrint->SetFormat(PT_LASTSTRING, szLine, ui::Tone::Text, 0, FALSE);
			break;
		}

		case RPL_UMODEIS:		// 221
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 2, TRUE);
			break;

		case RPL_LUSERCLIENT:	// 251
		case RPL_LUSEROP:		// 252
		case RPL_LUSERUNKNOWN:	// 253
		case RPL_LUSERCHANNELS:	// 254
		case RPL_LUSERME:		// 255
		case RPL_LOCALUSERS:	// 265
		case RPL_GLOBALUSERS:	// 266
		{
			CSInString(&pParse->lastString);
			const char *szLUser = pParse->lastString;
			if (szLUser)
			{
				if (pParse->nArgs >= 3)
				{	// add first arg as string prefix...  Necessary for commands 252-254
					strLine = pParse->args[2];
					strLine += " ";
				}
				strLine += szLUser;

				CCQuery* pQuery = m_queries.FindQuery(ctLUsersMOTD, NULL);

				if (pQuery)
				{
					m_strLUSER += strLine;
					m_strLUSER += "\n";
				}

				pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Info, 0, RPL_GLOBALUSERS == pParse->uCode);
			}
			break;
		}

		case RPL_USERHOST:		// 302
		{
			strLine.Format(IDS_USERHOST_PREFIX, pParse->lastString);
			pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Notice, 0, TRUE);
			break;
		}

		case RPL_ISON:			// 303
		{
			strLine.Format(IDS_ISON_PREFIX, pParse->lastString);
			pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Info, 0, TRUE);
			break;
		}

		case RPL_AWAY:			// 301
		{
			if (pParse->lastString && pParse->nArgs > 2)
			{
				strLine.LoadString(IDS_AWAYREPORT);
				VERIFY(ReplaceToken(strLine, CString("%1"), DecodeNickForScreen(pParse->args[2])));
				VERIFY(ReplaceToken(strLine, CString("%2"), pParse->lastString));

				pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Muted, 0, TRUE);
			}
			break;
		}

		case RPL_UNAWAY:		// 305
		case RPL_NOWAWAY:		// 306
		{
			pIrcPrint->SetFormat(PT_LASTSTRING, szLine, ui::Tone::Muted, 0, TRUE);
			break;
		}

		case RPL_WHOISUSER:		// 311
		{
			if (pParse->nArgs >= 5)
			{
				CSInString(&pParse->args[3]);	// user name

				// Get oldest queued ctWhoIs query object
				CCQuery*	pQuery = m_queries.FindQuery(ctWhoIs, NULL);

				// REGISB: pQuery can be NULL in user sends /RAW WHOIS KingArthur
				if (pQuery)
				{
					ASSERT(0 == stricmp(pQuery->GetNicknameMask(), pParse->args[2]));
					switch (pQuery->GetQueryPurpose())
					{
						case qpBanDlg:
						case qpKickDlg:
						{
							CString strBan;
							GetBanString(pParse->args[3], pParse->args[4], strBan);
							
							ASSERT(currentRoom);
							if (qpKickDlg == pQuery->GetQueryPurpose())
								currentRoom->DoKickDlg(pParse->args[2], strBan);
							else
							{
								g_strBan = strBan;
								CString strChannelName = pQuery->GetChannelName();
								sprintf(GetOutBuff(), "MODE %s +b\r\n", (LPCSTR)(LPCTSTR)strChannelName);
								currentRoom->SendMessageText(GetOutBuff());
							}
							break;
						}
						case qpGetIdent:
						{
							ShowIdentity(pParse->args[2], pParse->args[3], pParse->args[4]);
							break;
						}
						case qpIgnoreIdent:
						{
							CString	strFullName(pParse->args[3]);
							strFullName += "@";
							strFullName += pParse->args[4];
							WORD wFlags = (WORD)(UINT_PTR)pQuery->GetData();
							IgnoreUser(pParse->args[2], strFullName, wFlags & g_wIgnoreIdent, wFlags & g_wAutoIgnoreIdent);
							break;
						}
						default:
							ASSERT(FALSE);
					}
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
					pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3);
			}
			break;
		}

		case RPL_WHOISSERVER:	// 312
		case RPL_WHOISOPERATOR:	// 313
		case RPL_WHOISIDLE:		// 317
		case RPL_WHOISCHANNELS:	// 319
		case RPL_WHOISIP:		// 320
		{
			// Get oldest queued ctWhoIs query object
			if (m_queries.FindQuery(ctWhoIs, NULL))
				pIrcPrint->SetFormat(PT_NONE);
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3);
			break;
		}

		case RPL_ENDOFWHOIS:	// 318
		{
			if (pParse->nArgs >= 3)
			{
				// Get oldest queued ctWhoIs query object
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctWhoIs, &pos);
				
				// REGISB: pQuery can be NULL in user sends /RAW WHOIS KingArthur
				if (pQuery)
				{
					ASSERT(pos);
					ASSERT(0 == stricmp(pQuery->GetNicknameMask(), pParse->args[2]));
					m_queries.FreeRemoveAt(pos);
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
					pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3, TRUE);
			}
			break;
		}

		case RPL_WHOWASUSER:	// 314
		case RPL_ENDOFWHOWAS:	// 369
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3, pParse->uCode == RPL_ENDOFWHOWAS);
			break;
		}

		case RPL_LINKS:			// 364
		case RPL_ENDOFLINKS:	// 365
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3, pParse->uCode == RPL_ENDOFLINKS);
			break;
		}

		case RPL_CHANNELMODEIS:	// 324
		{
			if (pParse->nArgs >= 4)
			{
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3);		// may be overridden
	
				CChatDoc *doc = LookupDoc(pParse->args[2]);
				if (doc)
				{
					CRoomInfo	*pEnterInfo;
					INT			iRoomInfo;
					const char	*szArg2 = "", *szArg3 = "";
					if (pParse->nArgs >= 5)
						szArg2 = pParse->args[4];
					if (pParse->nArgs >= 6)
						szArg3 = pParse->args[5];
					ASSERT(doc->m_proto);
					doc->m_proto->m_strPassword = "";
					doc->m_proto->m_dwModes = 0;		// next ParseChannelMode is absolute, not relative
					pEnterInfo = theApp.GetRoomInfoFromName((LPCTSTR) pParse->args[2], &iRoomInfo, NULL != (char *)strchr(pParse->args[3], 'e') /*bCloneOK*/);
					ParseChannelMode(doc, *m_syntax, ModeChanges(*m_syntax, szLine, 2), pEnterInfo);
								
					if (currentRoom && pEnterInfo->m_bSetMode && !stricmp(pParse->args[2], currentRoom->m_strChannel))
					{	// set modes if requested on channel creation
						ASSERT(pEnterInfo == &g_enterInfo);
						doc->m_proto->ChatSetMode(pEnterInfo->m_dwModes, pEnterInfo->m_dwMaxUsers, pEnterInfo->m_strPassword);
						if (!pEnterInfo->m_strTopic.IsEmpty())
						{
							CString strControlFull = pEnterInfo->m_strTopic;
							if (pEnterInfo->m_prgdwTopicFormatting)
							{
								char* szCtrlFull = SzControlFull((LPCTSTR) pEnterInfo->m_strTopic, pEnterInfo->m_prgdwTopicFormatting);
								if (szCtrlFull)
								{
									strControlFull = CString(szCtrlFull);
									delete [] szCtrlFull;
								}
							}
							doc->m_proto->ChatSetTopic(strControlFull);
						}
					}

					if (iRoomInfo > 0)
						theApp.RemoveRoomInfo(iRoomInfo);
					else
						bInitEnterInfo(*pEnterInfo, "", NULL, NULL, 0L, FALSE);		// we've already taken care of the connecting sequence
				}

				// Get oldest queued ctGetChannelMode query object
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctGetChannelMode, &pos);

				if (pQuery)
				{
					ASSERT(pos);
					switch (pQuery->GetQueryPurpose())
					{
						case qpInitialMode:
							ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
							break;
						default:
							ASSERT(FALSE);
					}
					m_queries.FreeRemoveAt(pos);
					pIrcPrint->SetFormat(PT_NONE);
				}
			}
			break;
		}

		case RPL_NOTOPIC:		// 331
		{
			CCQuery*	pQuery;
			POSITION	pos;

			if ((pQuery = m_queries.FindQuery(ctTopic, &pos)) && qpInitialTopic == pQuery->GetQueryPurpose())
			{
				// Joining a room that has no topic: nothing to show.
				m_queries.FreeRemoveAt(pos);
				pIrcPrint->SetFormat(PT_NONE);
			}
			else if (pQuery)
			{
				ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
				ASSERT(qpListMembers == pQuery->GetQueryPurpose());
				pIrcPrint->SetFormat(PT_NONE);
				CString strEncodedChannel = pQuery->GetChannelName();
				CString strPrettyChannel  = pQuery->GetData() ? (LPTSTR) pQuery->GetData() : "";
				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);
				OnUserListAux(NULL, strEncodedChannel, strPrettyChannel);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3, TRUE);
			break;
		}

		case RPL_TOPIC:			// 332
		{
			if (pParse->nArgs >= 3 && pParse->lastString)
			{
				CString		strEncodedChannel;
				CString		strPrettyChannel;
				CString		strCtrlLessTopic;
				CDWordArray	rgdwFormattingTmp;
				CChatDoc*	pDoc = LookupDoc(pParse->args[2]);
				CCQuery*	pQuery = NULL;
				POSITION	pos = NULL;
				BOOL		bListMembers = FALSE;

				CSInString(&pParse->lastString, pParse->args[2], pDoc);

				strCtrlLessTopic = SzControlLess(pParse->lastString, &rgdwFormattingTmp);

				if (pDoc)
				{
					if (pDoc->m_proto->m_prgdwTopicFormatting)
						FreeAndNullFormatting(&pDoc->m_proto->m_prgdwTopicFormatting);

					pDoc->m_proto->m_prgdwTopicFormatting = CopyFormatting(&rgdwFormattingTmp);
					pDoc->m_proto->m_strTopic = strCtrlLessTopic;

					// Get oldest queued ctTopic query object
					pQuery = m_queries.FindQuery(ctTopic, &pos);
				}

				if (pDoc && pQuery)
				{
					ASSERT(pos);
					switch (pQuery->GetQueryPurpose())
					{
						case qpInitialTopic:
							ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
							break;
						case qpListMembers:
							ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
							bListMembers = TRUE;
							break;
						default:
							ASSERT(FALSE);
					}
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
				{
					if (pQuery = m_queries.FindQuery(ctTopic, &pos))
					{
						ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
						ASSERT(qpListMembers == pQuery->GetQueryPurpose());
						bListMembers = TRUE;
					}
					else
					{
						strLine = CString(pParse->args[2]) + " :" + strCtrlLessTopic;
						PushFormattingOffsets(&rgdwFormattingTmp, strlen(pParse->args[2]) + 2);
						pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Info, 0, TRUE);
						AddToStatus(*pIrcPrint, strLine, &rgdwFormattingTmp);
						// Don't display this a second time
					}
					pIrcPrint->SetFormat(PT_NONE);	
				}

				rgdwFormattingTmp.RemoveAll();

				if (pQuery && pos)
				{
					if (bListMembers)
					{
						strEncodedChannel = pQuery->GetChannelName();
						strPrettyChannel  = pQuery->GetData() ? (LPTSTR) pQuery->GetData() : "";
					}
					m_queries.FreeRemoveAt(pos);
				}

				if (bListMembers)
					OnUserListAux(NULL, strEncodedChannel, strPrettyChannel);
			}
			break;
		}

		case RPL_INVITING:		// 341
		{
			if (pParse->nArgs >= 4)
			{
				AcknowledgeInvite(DecodeNick(pParse->args[2]), DecodeChan(pParse->args[3]));  // don't know if it's MIC
				pIrcPrint->SetFormat(PT_NONE);
			}
			break;
		}

		case RPL_LISTSTART:		// 321
		case RPL_LISTXSTART:	// 811
		{
			enumCommandType	ct = (pParse->uCode == RPL_LISTSTART) ? ctList : ctListX;
			CCQuery*		pQuery = m_queries.FindQuery(ct, NULL);

			if (pQuery)
			{
				switch (pQuery->GetQueryPurpose())
				{
					case qpOnNewRoomEvent:
						break;
					case qpRoomListDlg:
					{
						sRoom = NULL;
						StartRoomList();
						break;
					}
					default:
						ASSERT(FALSE);
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Notice, 3);
			break;
		}

		case RPL_LIST:			// 322
		{
			if (pParse->nArgs >= 4 && pParse->lastString)
			{
				// Get oldest queued ctList query object
				CCQuery*	pQuery = m_queries.FindQuery(ctList, NULL);

				if (pQuery)
				{
					switch (pQuery->GetQueryPurpose())
					{
						case qpOnNewRoomEvent:
						{
							CCRule* pRule = (CCRule*) pQuery->GetData();
							ASSERT(pRule);
							if (pRule->bActive() && !pRule->bStopped())
							{
								CCDaemonExt* pDaemonExt = pRule->GetDaemonExt();
								ASSERT(pDaemonExt);
								pDaemonExt->bAddChannelToCurrentList(CString(pParse->args[2]));
							}
							break;
						}
						case qpRoomListDlg:
						{
							CRoom *pRoom = new CRoom;
							if (pRoom)
							{
								CSInString(&pParse->lastString);
								// Some IRC servers return * as the room name when the
								// room is private.
								if (!pParse->args[2] || pParse->args[2][0] != '*' || 
										pParse->args[2][1] != '\0')
								{
									pRoom->m_name = pParse->args[2];
									pRoom->m_prettyName = DecodeChan(pParse->args[2]);
									pRoom->m_nUsers = atoi(pParse->args[3]);
									pRoom->m_descr = pParse->lastString;
									pRoom->m_byteRegistered = FALSE;
									AddToRoomList(pRoom);  // PICS test done in OnChatRoomList
								}
							}
							break;
						}
						default:
							ASSERT(FALSE);
					}
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
					pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Notice, 3);
			}
			break;
		}

		case RPL_LISTXLIST:		// 812
		{
			// Get oldest queued ctListX query object
			CCQuery*	pQuery = m_queries.FindQuery(ctListX, NULL);

			if (pQuery)
			{
				switch (pQuery->GetQueryPurpose())
				{
					case qpOnNewRoomEvent:
					{
						CCRule* pRule = (CCRule*) pQuery->GetData();
						ASSERT(pRule);
						if (pRule->bActive() && !pRule->bStopped())
						{
							CCDaemonExt* pDaemonExt = pRule->GetDaemonExt();
							ASSERT(pDaemonExt);
							pDaemonExt->bAddChannelToCurrentList(CString(pParse->args[2]));
						}
						break;
					}
					case qpRoomListDlg:
					{
						if (sRoom)
						{
							AddToRoomList(sRoom, sbAddIt);
							sRoom = NULL;
						}
						if (pParse->nArgs >= 6 && pParse->lastString)
						{
							if (sRoom = new CRoom)
							{
								const char *szRoomName = pParse->args[2];
								BOOL bMIC = (strchr(pParse->args[3], 'y') != NULL);
								CSInString(&pParse->lastString, bMIC ? NULL : szRoomName);
								sRoom->m_name = szRoomName;
								sRoom->m_prettyName = DecodeChan(szRoomName, bMIC);
								sRoom->m_nUsers = atoi(pParse->args[4]);
								sRoom->m_descr = SzControlLess(pParse->lastString, NULL);
								sRoom->m_byteRegistered = (strchr(pParse->args[3], 'r') != NULL);
								sbAddIt = TRUE;
							}
						}
						break;
					}
					default:
						ASSERT(FALSE);
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Notice, 3);
			break;
		}

		case RPL_LISTXPICS:		// 813
		{
			if (m_queries.FindQuery(ctListX, NULL))
				pIrcPrint->SetFormat(PT_NONE);
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Notice, 3);
			break;
		}

		case RPL_LISTEND:		// 323
		case RPL_LISTXTRUNC:	// 816
		case RPL_LISTXEND:		// 817
		{
			// Get oldest queued ctList query object
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(pParse->uCode == RPL_LISTEND ? ctList : ctListX, &pos);

			if (pQuery)
			{
				ASSERT(pos);
				m_queries.RemoveAt(pos);
				switch (pQuery->GetQueryPurpose())
				{
					case qpOnNewRoomEvent:
					{
						CCRule*	pRule = (CCRule*) pQuery->GetData();
						ASSERT(pRule);
						if (pRule->bActive() && !pRule->bStopped())
						{
							CCDaemonExt* pDaemonExt = pRule->GetDaemonExt();
							ASSERT(pDaemonExt);
							VERIFY(pDaemonExt->bOnEndOfListing(&(theApp.m_dynaRules), pRule, pQuery->GetQueryPurpose()));
						}
						break;
					}
					case qpRoomListDlg:
					{
						if (sRoom)
						{
							AddToRoomList(sRoom, sbAddIt);
							sRoom = NULL;
						}
						EndRoomList();
						break;
					}
					default:
						ASSERT(FALSE);
				}
				delete pQuery;
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Notice, 3, TRUE);
			break;
		}

		case RPL_NAMEREPLY:		// 353
		{
			// Get oldest queued ctNames query object
			POSITION	pos;
			CCQuery*	pQuery;

			// We might not have gotten a RPL_TOPIC (332) reply and need to remove the qpInitialTopic cell
			if (pQuery = m_queries.FindQuery(ctTopic, &pos))
			{
				ASSERT(pos);
				switch (pQuery->GetQueryPurpose())
				{
					case qpInitialTopic:
						ASSERT(0 == strcmp(pParse->args[3], pQuery->GetChannelName()));
						break;
					default:
						ASSERT(FALSE);
				}
				m_queries.FreeRemoveAt(pos);
			}

			if (pQuery = m_queries.FindQuery(ctNames, NULL))
			{
				switch (pQuery->GetQueryPurpose())
				{
					case qpInitialNames:
					{
						CChatDoc* pDoc = pParse->nArgs >= 4 ? LookupDoc(pParse->args[3]) : NULL;
						if (pParse->lastString && pDoc)
							if (bForEachWord(pParse->lastString, bSingleJoin, pDoc, 0L, " "))
								theApp.m_dynaRules.bMatchAndApplyRules(eOnJoin, NULL, NULL, CString(GetMyServer()), CString(GetMyNickName())+"!"+GetMyIdent(), pDoc->m_proto->m_strChannel, CString(""));
						break;
					}
					default:
						ASSERT(FALSE);
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Muted, 4);
			break;
		}

		case RPL_ENDOFNAMES:	// 366
		{
			// Get oldest queued ctNames query object
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(ctNames, &pos);

			if (pQuery)
			{
				ASSERT(pos);
				BOOL bJoined = FALSE;
				switch (pQuery->GetQueryPurpose())
				{
					case qpInitialNames:
						ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
						bJoined = TRUE;
						break;
					default:
						ASSERT(FALSE);
				}
				m_queries.FreeRemoveAt(pos);
				pIrcPrint->SetFormat(PT_NONE);
				// Recent history, then who is here and the topic.
				if (bJoined && pParse->nArgs >= 3)
					RoomJoined(pParse->args[2]);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Muted, 3, TRUE);
			break;
		}

		case RPL_WHOREPLY:		// 352
		{
			if (pParse->nArgs >= 8)
			{
				// Get oldest queued ctWho query object
				CCQuery*	pQuery = m_queries.FindQuery(ctWho, NULL);

				if (pQuery)
				{
					switch (pQuery->GetQueryPurpose())
					{
						case qpOnConnectEvent:
						case qpOnDisconnectEvent:
						case qpOnNotification:
						{
							// Make sure this server answer matches to the query's pPrUserMatch filter
							ASSERT(pQuery->GetPrUserMatch());
							if (bIsMatch(pQuery->GetPrUserMatch(), pParse->args[6], pParse->args[3], pParse->args[4]))
							{
								CCRule*		pRule = NULL;
								CCNotif*	pNotif = NULL;

								if (qpOnNotification == pQuery->GetQueryPurpose())
								{
									pNotif = (CCNotif*) pQuery->GetData();
									ASSERT(pNotif);
								}
								else
								{
									pRule = (CCRule*) pQuery->GetData();
									ASSERT(pRule);
								}

								if ((pRule && pRule->bActive() && !pRule->bStopped()) ||
									(pNotif && pNotif->bActive()))
								{
									CCDaemonExt* pDaemonExt = pRule ? pRule->GetDaemonExt() : pNotif->GetDaemonExt();
									ASSERT(pDaemonExt);
									CUser* pUser = CreateUserFromWhoReply(pParse);
									if (pUser)
									{
										if (!pDaemonExt->bAddUserToCurrentList(pUser))
											pUser->Release();
									}
								}
							}
							break;
						}

						case qpInitialWho:
						case qpUserListDlg:
						{
							CSInString(&pParse->args[3]);

							if (qpInitialWho == pQuery->GetQueryPurpose())
								UpdateIgnoreOnEntry(pParse->args[2], pParse->args[6], pParse->args[3], pParse->args[4]);
							else
							{
								CUser* pUser = CreateUserFromWhoReply(pParse);
								if (pUser)
									AddToUserList(pUser);
							}
							break;
						}

						default:
							ASSERT(FALSE);
					}
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
					pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Muted, 3);
			}
			break;
		}

		case RPL_ENDOFWHO:		// 315
		{
			// Get oldest queued ctWho query object
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(ctWho, &pos);

			if (pQuery)
			{
				ASSERT(pos);
				m_queries.RemoveAt(pos);
				switch (pQuery->GetQueryPurpose())
				{
					case qpOnConnectEvent:
					case qpOnDisconnectEvent:
					case qpOnNotification:
					{
						CCRule*		pRule = NULL;
						CCNotif*	pNotif = NULL;

						if (qpOnNotification == pQuery->GetQueryPurpose())
						{
							pNotif = (CCNotif*) pQuery->GetData();
							ASSERT(pNotif);
						}
						else
						{
							pRule = (CCRule*) pQuery->GetData();
							ASSERT(pRule);
						}

						if ((pRule && pRule->bActive() && !pRule->bStopped()) ||
							(pNotif && pNotif->bActive()))
						{
							CCDaemonExt* pDaemonExt = pRule ? pRule->GetDaemonExt() : pNotif->GetDaemonExt();
							ASSERT(pDaemonExt);
							if (pRule)
								VERIFY(pDaemonExt->bOnEndOfListing(&(theApp.m_dynaRules), pRule, pQuery->GetQueryPurpose()));
							else
								VERIFY(pDaemonExt->bOnEndOfListing(&(theApp.m_dynaNotifs), pNotif));
						}
						break;
					}
					case qpInitialWho:
					case qpUserListDlg:
					{
						if (qpUserListDlg == pQuery->GetQueryPurpose())
							EndUserList();
						break;
					}
					default:
						ASSERT(FALSE);
				}
				delete pQuery;
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Muted, 3, TRUE);
			break;
		}

		case RPL_INFO:			// 371
		case RPL_ENDOFINFO:		// 374
		case RPL_VERSION:		// 351
		case RPL_TIME:			// 391
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 3, pParse->uCode != RPL_INFO);
			break;
		}
		
		case RPL_BANLIST:		// 367
		{
			// <channel> <banid>
			if (pParse->nArgs >= 4)
			{
				g_arrayBans.Add(DecodeNick(pParse->args[3]));
				pIrcPrint->SetFormat(PT_NONE);
			}
			break;
		}

		case RPL_ENDOFBANLIST:	// 368
		{
			// <channel> :End of channel ban list
			
			// Get oldest queued ctSetChannelMode query object
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(ctSetChannelMode, &pos);

			if (pQuery)
			{
				ASSERT(qpComSetChannelMode == pQuery->GetQueryPurpose());
				ASSERT(0 == stricmp(pQuery->GetChannelName(), pParse->args[2]));
				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);
			}

			pIrcPrint->SetFormat(PT_NONE);
			DoBanDlg(pParse->args[2], g_strBan, g_arrayBans);
			g_strBan = "";
			g_arrayBans.RemoveAll();
			break;
		}

		case RPL_MOTDSTART:		// 375
		{
			// The message of the day goes to the status window, under its heading.
			strLine = pParse->lastString ? pParse->lastString : "Message of the Day";
			pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Accent, 0, TRUE);
			break;
		}

		case RPL_MOTD:			// 372
		case RPL_MOTD2:			// 377
		{
			// 377 used by irc.sprynet.com
			const char *szMOTD = pParse->lastString;

			if (szMOTD)
			{
				if (strncmp(szMOTD, "- ", 2) == 0)
					szMOTD += 2;
				if (strcmp(szMOTD, "-") == 0)
					szMOTD++;
				m_strMOTD += szMOTD;
				m_strMOTD += "\r\n";
				strLine = szMOTD;
				strLine += "\r";
			}

			pIrcPrint->SetFormat(PT_WHOLESTRING, strLine, ui::Tone::Text);
			break;
		}

		case RPL_ENDOFMOTD:		// 376
		{
			// Get oldest queued ctLUsersMOTD query object
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(ctLUsersMOTD, &pos);
			BOOL		bNewLine = (!pQuery || pQuery->GetQueryPurpose() == qpInitialLUsersMOTD);

			if (pQuery)
			{
				// Asked for from the menu: bring the status window, which has it, forward.
				if (pQuery->GetQueryPurpose() == qpLUsersMOTD)
					theApp.ShowStatusWindow();

				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);
			}

			m_strMOTD = "";
			m_strLUSER = "";
			pIrcPrint->SetFormat(PT_NONE, "", ui::Tone::Text, 0, bNewLine);
			theApp.m_bDisableMOTD = FALSE;
			break;
		}

		case RPL_YOUREOPER:		// 381
		case RPL_YOUREADMIN:	// 386
		{
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Info, 2, TRUE);
			break;
		}

		case RPL_IRCX:			// 800
		{
			// Prefix		 = "keezer"
			// pParse->args[0] = "800"
			// pParse->args[1] = "*"						// no nickname specified yet
			// pParse->args[2] = "0|1"					// we asked to turn into the IRCX mode or not
			// pParse->args[3] = "0"						// IRCX version number
			// pParse->args[4] = "NTLM,ANON"				// security packages available
			// pParse->args[5] = "512"					// max message length
			// pParse->args[6] = "*"

			// ASSERT('*' == pParse->args[1][0]);
			POSITION	pos;
			CCQuery*	pQuery = m_queries.FindQuery(ctModeIsIrcX, &pos);

			if (!pQuery)
				pQuery = m_queries.FindQuery(ctIrcX, &pos);

			if (pQuery)
			{
				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);

				// is this the first instance of 800 or the second?
				if ('0' == pParse->args[2][0])
				{
					// first instance, we're still in IRC mode
					m_bIrcXServer = TRUE;

					m_bJustSentModeIsIrcX = FALSE;

					// 800 <nick> <state> <version> <packages> <maxmsg> [<options>]. The
					// legacy parser drops a trailing options parameter, so read the
					// full parameter list. A package list of "*" or none means no
					// security packages: an anonymous IRC login is expected. Onyx
					// lists its SASL mechanisms here; those are used through CAP,
					// not IRCX AUTH, so they do not count as packages either.
					const auto message = ircv3::parse(szLine);
					const std::vector<std::string> noParams;
					const auto& params = message ? message->parameters : noParams;
					const std::string packages = params.size() > 3 ? params[3] : std::string();
					size_t start = 0;
					while (start <= packages.size())
					{
						size_t end = packages.find(',', start);
						if (end == std::string::npos) end = packages.size();
						const std::string pack = packages.substr(start, end - start);
						const bool sasl = !_strnicmp(pack.c_str(), "SCRAM-", 6) || !stricmp(pack.c_str(), "PLAIN") ||
										  !stricmp(pack.c_str(), "EXTERNAL") || !stricmp(pack.c_str(), "SESSION-TOKEN") ||
										  !stricmp(pack.c_str(), "OAUTHBEARER") || !_strnicmp(pack.c_str(), "ECDSA-", 6);
						if (pack.empty() || pack == "*" || !stricmp(g_szAnon, pack.c_str()))
							m_bAnonAllowed = TRUE;
						else if (!sasl)
							m_rgszSvrSecuPack.Add(pack.c_str());
						start = end + 1;
					}
					if (m_rgszSvrSecuPack.GetSize() == 0)
						m_bAnonAllowed = TRUE;

					// Read the max message length
					SHORT nMaxMsgLength = params.size() > 4 ? (SHORT) atoi(params[4].c_str()) : 0;

					// Is the max length bigger than our current buffers?
					if (m_nMaxMsgLength < nMaxMsgLength)
					{
						HrInitAlloc(nMaxMsgLength);
						theApp.HrAllocBuffer(nMaxMsgLength);
					}

					// REGISB: revisit since HrInitAlloc might return OOM

					// finally switch to IRCX mode
					GetIrcProto()->bExecuteQuery(qpIrcX, ctIrcX, dtMax, NULL, "", "");
				}
				else
				{
					// second instance, we're already in IRCX mode
					// Login Time
					HrIrcXLogin(TRUE /*bForceNextPackage*/);
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			else
				pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3, TRUE);
			break;
		}

		case RPL_ACCESSADD:		// 801
		case RPL_ACCESSDELETE:	// 802
		case RPL_ACCESSSTART:	// 803
		case RPL_ACCESSLIST:	// 804
		case RPL_ACCESSEND:		// 805
		case RPL_EVENTADD:		// 806
		case RPL_EVENTDEL:		// 807
		case RPL_EVENTSTART:	// 808
		case RPL_EVENTLIST:		// 809
		case RPL_EVENTEND:		// 810
			pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3, pParse->uCode != RPL_ACCESSLIST && pParse->uCode == RPL_EVENTLIST);
			break;

		case RPL_PROPLIST:		// 818
		{
			if (pParse->nArgs >= 4)
			{
				// Get oldest queued ctPropGet query object
				CCQuery*	pQuery = m_queries.FindQuery(ctPropGet, NULL);

				if (pQuery)
				{
					ASSERT(GetIrcProto());
					switch (pQuery->GetQueryPurpose())
					{
						case qpJoinBackUrl:
						{
							ASSERT(0 == lstrcmpi(pParse->args[3], "CLIENT"));
							GetIrcProto()->HandleClientDataChange (pParse->lastString);
							break;
						}
						default:
							ASSERT(FALSE);
					}
					pIrcPrint->SetFormat(PT_NONE);
				}
				else
					pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Text, 3, TRUE);
			}
			break;
		}

		case RPL_PROPEND:		// 819
		{
			if (pParse->nArgs >= 3)
			{
				// Get oldest queued ctPropGet query object
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctPropGet, &pos);

				if (pQuery)
				{
					ASSERT(GetIrcProto());
					ASSERT(pos);
					m_queries.RemoveAt(pos);
					switch (pQuery->GetQueryPurpose())
					{
						case qpJoinBackUrl:
						case qpMax:
							break;
						default:
							ASSERT(FALSE);
					}
					delete pQuery;
				}
				pIrcPrint->SetFormat(PT_NONE);
			}
			break;
		}
	}
}


void CIrcSocket::HandleErrorCode(char *szLine, PIRCPARSE pParse, CIrcPrint *pIrcPrint)
{
	CString		strMesg;
	BOOL		bDisplayErrorInStatusWindow = FALSE;
	CHAR*		szChannelName = NULL;
	INT			iRoomIndex = -1;
	CRoomInfo*	pEnterInfo = NULL;
	// A server that negotiates IRCv3 capabilities (UnrealIRCd, Solanum,
	// InspIRCd) uses 900-908 for SASL and 910 and later for its own lists,
	// never with the meanings MIC 1.0 servers gave them.
	const BOOL	bModernServer = !m_guestCaps.empty() || m_capabilities->listing_complete();

	ASSERT(pParse);
	ASSERT(pIrcPrint);
	ASSERT(pParse->uCode);

	switch (pParse->uCode)
	{
		default:
		{
			// "Cannot join channel (+r)", "(+z)", "(IRCops only)" and the like:
			// UnrealIRCd 477/489/520, Solanum 477/480, InspIRCd 477/489.
			if (pParse->nArgs > 2 && CHANNELPREFIX(pParse->args[2][0]) && pParse->lastString &&
				pParse->uCode >= 470 && pParse->uCode < 530)
			{
				CString strReason(pParse->lastString);
				CString strLower(strReason);
				strLower.MakeLower();
				if (strLower.Find("join") >= 0)
				{
					strMesg.Format("Cannot join %s: %s", (LPCTSTR) DecodeChan(pParse->args[2]), (LPCTSTR) strReason);
					AfxMessageBox(strMesg);
					szChannelName = pParse->args[2];
					break;
				}
			}
			#ifdef DEBUG
				TRACE("Untreated error: sender nick = %s, mach = %s, user = %s, error = %s, last string = %s\n", 
				pParse->nick ? pParse->nick : "", 
				pParse->machine ? pParse->machine : "", 
				pParse->user ? pParse->user : "", 
				pParse->args[0] ? pParse->args[0] : "",
				pParse->lastString ? pParse->lastString : "");
			#endif // DEBUG
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_NOSUCHNICK:
		{
			//:chloe1 401 <mynick> <nick|channel> :No such nick/channel
			if (CHANNELPREFIX(pParse->args[2][0]))
			{
				// No such channel
				strMesg.Format(IDS_ERR_NOSUCHCHANNEL, DecodeChan(pParse->args[2]));	// don't know if it's MIC
			}
			else
			{
				// No such nickname
				strMesg.Format(IDS_ERR_NOSUCHNICK, DecodeNick(pParse->args[2]));
				bFreeModeCell(NULL, pParse->args[2]);
			}
			AfxMessageBox(strMesg);
			break;
		}

		case ERR_NOSUCHCHANNEL:		// 403
		{
			if (pEnterInfo = theApp.GetRoomInfoFromName((LPCTSTR) pParse->args[2], &iRoomIndex, FALSE /*bCloneOK*/, TRUE /*bNullOK*/))
				ShowBadChannelName(pParse->nArgs > 2 ? pParse->args[2] : "");
			else
			{
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctTopic, &pos);

				iRoomIndex = 0;

				if (pQuery && qpListMembers == pQuery->GetQueryPurpose())
				{
					ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
					ASSERT(pos);
					m_queries.FreeRemoveAt(pos);

					strMesg.Format(IDS_ERR_NOSUCHCHANNELANYMORE, DecodeChan(pParse->args[2]));	// don't know if it's MIC

					// we need to re-enable the button
					if (cui.m_pvRoomList)
					{
						CRoomList*	pRoomList = (CRoomList*) cui.m_pvRoomList;
						CWnd*		pBtn1 = pRoomList->GetDlgItem(IDC_RESET_LIST);
						CWnd*		pBtn2 = pRoomList->GetDlgItem(IDC_LISTMEMBERS);
						
						if (pBtn1 && pBtn2)
						{
							pBtn2->EnableWindow(TRUE);
							pRoomList->GotoDlgCtrl(pBtn1);
							pRoomList->NextDlgCtrl();
						}
					}
				}
				else
				{
					strMesg.Format(IDS_ERR_NOSUCHCHANNEL, DecodeChan(pParse->args[2]));	// don't know if it's MIC
					bFreeModeCell(pParse->args[2], pParse->args[2]);
				}
				AfxMessageBox(strMesg);
			}
			break;
		}

		case ERR_TOOMANYCHANNELS:	// 405
		{
			AfxMessageBox(IDS_ERR_TOOMANYCHANNELS);
			break;
		}

		case ERR_NOMOTD:			// 422
		{
			ASSERT(m_strMOTD.IsEmpty());
			
			strMesg.LoadString(IDS_ERR_NOMOTD);
			pIrcPrint->SetFormat(PT_WHOLESTRING, strMesg, ui::Tone::Info, 0, TRUE);
			AddToStatus(*pIrcPrint, strMesg, NULL);

			// Get oldest queued ctLUsersMOTD query object
			POSITION pos;
			CCQuery* pQuery = m_queries.FindQuery(ctLUsersMOTD, &pos);

			if (pQuery)
			{
				if (pQuery->GetQueryPurpose() == qpLUsersMOTD)
					theApp.ShowStatusWindow();

				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);
			}
			m_strLUSER = "";
			theApp.m_bDisableMOTD = FALSE;

			break;
		}

		case ERR_NONICKNAMEGIVEN:	// 431
		case ERR_ERRONEUSNICKNAME:	// 432
		case ERR_NICKNAMEINUSE:		// 433
		{
			// <me> <nick> :reason; before registration <me> is "*".
			int		iIndex = (ERR_NONICKNAMEGIVEN == pParse->uCode) ? 1 : 2;
			char*	szBadNick = pParse->nArgs >= (iIndex+1) ? pParse->args[iIndex] : "";
			GetIrcProto()->TryNewNick((ERR_NICKNAMEINUSE == pParse->uCode) ? ID_ERR_DUPED_NICK : ID_ERR_BAD_NICK, m_bIrcXServer ? DecodeNick(szBadNick) : szBadNick);
			break;
		}

		case ERR_UNAVAILRESOURCE:	// 437
		{
			// <nick|channel> :Nick/channel is temporarily unavailable. While
			// registering this is a held nickname: ask for another.
			if (pParse->nArgs > 2 && !CHANNELPREFIX(pParse->args[2][0]) &&
				GetIrcProto() && GetIrcProto()->GetConnectionStatus() == CX_CONNECTING)
				GetIrcProto()->TryNewNick(ID_ERR_DUPED_NICK, pParse->args[2]);
			else
				bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_NICKCOLLISION:		// 436
		{
			AfxMessageBox(IDS_ERR_NICKCOLLISION);
			break;
		}

		case ERR_NICKTOOFAST:		// 438
		{
			AfxMessageBox(IDS_ERR_NICKTOOFAST);
			break;
		}

		case ERR_NICKNOCHANGE:		// 439
		{
			AfxMessageBox(IDS_ERR_NICKNOCHANGE);
			break;
		}

		case ERR_NOTONCHANNEL:		// 442
		{
			// <channel> :You're not on that channel
			CCQuery*	pQuery;
			POSITION	pos;

			if (pQuery = m_queries.FindQuery(ctTopic, &pos))
			{
				// happens on irc.dal.net for example when trying to get the topic of a channel
				// in order to list its members.
				ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
				ASSERT(qpListMembers == pQuery->GetQueryPurpose());
				CString strEncodedChannel = pQuery->GetChannelName();
				CString strPrettyChannel  = pQuery->GetData() ? (LPTSTR) pQuery->GetData() : "";
				ASSERT(pos);
				m_queries.FreeRemoveAt(pos);
				OnUserListAux(NULL, strEncodedChannel, strPrettyChannel);
			}
			else
			{
				bFreeModeCell(pParse->args[2], NULL);
				bDisplayErrorInStatusWindow = TRUE;
			}
			break;
		}

		case ERR_NOTREGISTERED:		// 451
		{
			// :You have not registered
			HrModeIsIrcXFailure();
			break;
		}

		case ERR_NEEDMOREPARAMS:	// 461
		{
			// <command> :Not enough parameters
			bFreeModeCell(NULL, NULL);
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_PASSWDMISMATCH: 	// 464
		{
			// Wrong password for plaintext, for oper keyword.
			HRESULT hr = HrIrcSetOper (m_pszUserName, NULL);
			break;
		}

		case ERR_YOUREBANNEDCREEP:	// 465
		{
			AfxMessageBox(IDS_ERR_YOUREBANNEDCREEP);
			break;
		}

		case ERR_YOUWILLBEBANNED:	// 466
		{
			AfxMessageBox(IDS_ERR_YOUWILLBEBANNED);
			break;
		}

		case ERR_KEYSET:			// 467
		{
			// <channel> :Channel key already set
			bFreeModeCell(pParse->args[2], NULL);
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_CHANNELISFULL:		// 471
		{
			strMesg.Format(ID_ERR_CHANNELISFULL, DecodeChan(pParse->args[2]));	// don't know if it's MIC
			AfxMessageBox(strMesg);
			break;
		}

		case ERR_UNKNOWNMODE:		// 472
		{
			// <char> :is unknown mode char to me
			bFreeModeCell(NULL, NULL);
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_INVITEONLYCHAN:	// 473
		{
			strMesg.Format(ID_ERR_INVITEONLY, DecodeChan(pParse->args[2]));	// don't know if it's MIC
			AfxMessageBox(strMesg);
			break;
		}

		case ERR_BANNEDFROMCHAN:	// 474
		{
			strMesg.Format(ID_ERR_BANNEDFROMCHAN, DecodeChan(pParse->args[2]));	// don't know if it's MIC
			AfxMessageBox(strMesg);
			break;
		}

		case ERR_BADCHANNELKEY:		// 475
		{
			pEnterInfo = theApp.GetRoomInfoFromName((LPCTSTR) pParse->args[2], &iRoomIndex);
			OnBadChannelPassword(*pEnterInfo);
			break;
		}

		case ERR_CHANOPRIVSNEEDED:	// 482
		{
			// <channel> :You're not channel operator
			if (!bFreeModeCell(pParse->args[2], NULL))
			{
				// Does this come from a TOPIC command that failed?
				// Get oldest queued ctTopic query object
				POSITION	pos;
				CCQuery*	pQuery = m_queries.FindQuery(ctTopic, &pos);

				if (pQuery)
				{
					// this should not happen because UI does not allow this situation
					ASSERT(pos);
					switch (pQuery->GetQueryPurpose())
					{
						case qpSetTopic:
							ASSERT(0 == strcmp(pParse->args[2], pQuery->GetChannelName()));
							break;
						default:
							ASSERT(FALSE);
					}
					m_queries.FreeRemoveAt(pos);
				}
			}
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}

		case ERR_UMODEUNKNOWNFLAG:	// 501
			// :Unknown MODE flag
		case ERR_USERSDONTMATCH:	// 502
			// :Can't change mode for other users
		{
			bFreeModeCell(NULL, "");
			bDisplayErrorInStatusWindow = TRUE;
			break;
		}
		
		case ERR_NOJOINDYNAMIC:		// 552
		{
			AfxMessageBox(IDS_ERR_NOJOINDYNAMIC);
			break;
		}

		case ERR_NODYNAMICCHANNELS:	// 553
		{
			AfxMessageBox(IDS_ERR_NODYNAMICCHANNELS);
			break;
		}

		case ERR_AUTHONLY:			// 556
		{
			AfxMessageBox(IDS_ERR_AUTHONLY);
			break;
		}

		case ERR_CANNOTCREATEDYNAMIC:	// or ERR_BADFUNCTION 902
		{
			if (!m_bIrcXServer && !bModernServer)
			{
				// ERR_CANNOTCREATEDYNAMIC case
				AfxMessageBox(IDS_ERR_NODYNAMICCHANNELS);
			}
			// else ERR_BADFUNCTION case not treated
			break;
		}

		case ERR_ONLYAUTHCANJOIN:	// or ERR_BADTAG 904
		{
			if (!m_bIrcXServer && !bModernServer)
			{
				// ERR_ONLYAUTHCANJOIN case
				AfxMessageBox(IDS_ERR_AUTHONLY);
			}
			// else ERR_BADTAG case not treated
			break;
		}

		case ERR_CANNOTCHANGENICK:	// or ERR_BADPROPERTY 905
		{
			if (!m_bIrcXServer && !bModernServer)
			{
				// ERR_CANNOTCHANGENICK case
				AfxMessageBox(IDS_ERR_NICKNOCHANGE);
			}
			// else ERR_BADPROPERTY case not treated
			break;
		}

		case ERR_CANNOTJOINDYNAMIC:		// or ERR_RESOURCE 907
		{
			if (!m_bIrcXServer && !bModernServer)
			{
				// ERR_CANNOTJOINDYNAMIC case
				AfxMessageBox(IDS_ERR_NOJOINDYNAMIC);
			}
			// else ERR_RESOURCE case not treated
			break;
		}

		case ERR_AUTHENTICATIONFAILED:	// 910
		{
			// InspIRCd lists access entries (+w) with 910 and 911.
			if (!m_bIrcXServer)
			{
				bDisplayErrorInStatusWindow = TRUE;
				break;
			}
			// ":<servername> 910 * <secupackage> : Authentication failed
			// User account information provided was wrong, let's try again...
			// Display appropriate error message
			AfxMessageBox(ID_ERR_BADUSERINFO);
			m_bAuthFailed = TRUE;
			HrIrcXLogin(FALSE /*bForceNextPackage*/);
			break;
		}

		case ERR_UNKNOWNPACKAGE:	// 912
		{
			if (!m_bIrcXServer)
			{
				bDisplayErrorInStatusWindow = TRUE;
				break;
			}
			// ":<servername> 912 * <secupackage> : Unsupported authentication package
			// This error should theoretically never occur, just here to be on the safe side
			// Try next security package, or fail
			HrIrcXLogin(TRUE /*bForceNextPackage*/);
			break;
		}

		case ERR_NOSUCHOBJECT:		// 924
			// A property query of ours already has its answer.
			if (!m_queries.FindQuery(ctPropGet, NULL))
				bDisplayErrorInStatusWindow = TRUE;
			break;
	}

	// Set the szChannelName variable
	switch (pParse->uCode)
	{
		// IRC/IRCX common errors
		case ERR_USERONCHANNEL:
			// <nick> <channel> :is already on channel
			szChannelName = pParse->args[3];
			break;
				
		case ERR_NOSUCHNICK:
			// <nick/channel> :No such nick/channel
			szChannelName = pParse->args[2];
			break;

		case ERR_INVITEONLYCHAN:
			// <channel> :Cannot join channel (+i)
		case ERR_CHANNELISFULL:
			// <channel> :Cannot join channel (+l)
		case ERR_NOSUCHCHANNEL:
			// <channel> :No such channel
		case ERR_BANNEDFROMCHAN:
			// <channel> :Cannot join channel (+b)
		case ERR_BADCHANNELKEY:
			// <channel> :Cannot join channel (+k)
		case ERR_TOOMANYCHANNELS:
			// <channel> :You have joined too many channels
			szChannelName = pParse->args[2];
	}

	if (m_bIrcXServer)
		switch (pParse->uCode)
		{
			// IRCX only errors
			case ERR_NOJOINDYNAMIC:
				// <Channel> :Cannot join dynamic channels due to admin restriction
			case ERR_NODYNAMICCHANNELS:
				// <Channel> :Cannot create dynamic channels due to admin restriction
			case ERR_AUTHONLY:
				// <Channel> :Only authenticated users may join channel
			case ERR_CHANNELEXIST:
				// <Channel> :Channel already exists.
				szChannelName = pParse->args[2];
				break;

			case ERR_NOACCESS:
				// <*|ChannelName> :No access
				if (_tcscmp("*", pParse->args[2]))
					szChannelName = pParse->args[2];
				break;
		}
	else if (!bModernServer)
		switch (pParse->uCode)
		{
			// MIC 1.0 errors
			case ERR_CANNOTJOINMICONLY:
				// <channel> :Cannot join MIC only channel with IRC client
			case ERR_CANNOTJOINFROMREMOTE:
				// <channel> :Cannot join channel from remote server (+r)
			case ERR_CANNOTCREATEDYNAMIC:
				// <channel> :Cannot create dynamic channels (admin)
			case ERR_ONLYAUTHCANJOIN:
				// <channel> :Only authenticated users may join channel
			case ERR_CANNOTJOINDYNAMIC:
				// <channel> :Cannot join dynamic channels due to admin restriction"
				szChannelName = pParse->args[2];
		}

	if (szChannelName)
	{
		// Try to find the opening channel in our list
		if (-1 == iRoomIndex)
			pEnterInfo = theApp.GetRoomInfoFromName((LPCTSTR) szChannelName, &iRoomIndex, FALSE /*bCloneOK*/);

		if (pEnterInfo && iRoomIndex > 0)
			theApp.RemoveRoomInfo(iRoomIndex);
	}

	if (bDisplayErrorInStatusWindow)
		pIrcPrint->SetFormat(PT_OFFSET, szLine, ui::Tone::Error, 3, TRUE);	
	else
		pIrcPrint->SetFormat(PT_NONE);
}


BOOL CIrcSocket::bFreeModeCell(LPCTSTR szChannel, LPCTSTR szNickname)
{
	// is there a queued ctSetChannelMode or ctSetUserMode cell with query purpose == qpComSetChannelMode or qpComSetUserMode?

	// Get oldest queued ctSetUserMode and ctSetChannelMode query object
	POSITION	pos1, pos2;
	LONG		lRank1, lRank2;
	CCQuery*	pQuery1 = NULL;
	CCQuery*	pQuery2 = NULL;

	if (szNickname || (!szNickname && !szChannel))
		pQuery1 = m_queries.FindQuery(ctSetUserMode, &pos1, &lRank1);

	if (szChannel || (!szNickname && !szChannel))
		pQuery2 = m_queries.FindQuery(ctSetChannelMode, &pos2, &lRank2);
		
	if (!pQuery1 || qpComSetUserMode != pQuery1->GetQueryPurpose())
		lRank1 = 0L;

	if (!pQuery2 || qpComSetChannelMode != pQuery2->GetQueryPurpose())
		lRank2 = 0L;
			
	if (lRank1 && (!lRank2 || lRank1 < lRank2))
	{
		ASSERT(pos1);
		m_queries.FreeRemoveAt(pos1);
		return TRUE;
	}
	if (lRank2 && (!lRank1 || lRank2 < lRank1))
	{
		ASSERT(pos2);
		m_queries.FreeRemoveAt(pos2);
		return TRUE;
	}
	return FALSE;
}


void 			
CIrcSocket::SetAuthentication(
UINT   nType, 
LPCSTR pszUserName,
LPCSTR pszPassword, 
LPCSTR pszCustomPkg)
{
	m_rgszUsrSecuPack.RemoveAll ();
	m_nAuthenticationType = nType;
	m_bAnonAllowed = FALSE;
	free (m_pszUserName);
	FreePassword(m_pszPassword);
	m_pszUserName = pszUserName != NULL ? strdup (pszUserName) : NULL;
	m_pszPassword = pszPassword != NULL ? strdup (pszPassword) : NULL;
	if (pszCustomPkg != NULL && m_nAuthenticationType == authtypeCustomPackages)
	{
		BOOL bEnd;
		CString str (pszCustomPkg);
		LPSTR szHeadTmp = str.GetBuffer (str.GetLength ());
		LPSTR szTmp = szHeadTmp;
		ASSERT('\0' != *szHeadTmp);
		do
		{
			if ((',' == *szTmp) || (bEnd = ('\0' == *szTmp)))
			{
				*szTmp = '\0';
				m_rgszUsrSecuPack.Add(szHeadTmp);
				if (!bEnd) 
					szHeadTmp = ++szTmp;
			}
			else
			{
				szTmp++;
			}
		} while (!bEnd);
		str.ReleaseBuffer ();
	}
}
