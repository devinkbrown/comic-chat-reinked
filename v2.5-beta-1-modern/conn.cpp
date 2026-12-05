// conn.cpp: one connection for each server; see conn.h.
#include "stdafx.h"
#include "../portable-client/ircv3.h"
#include "resource.h"
#include "userinfo.h"
#include "chatprot.h"
#include "chat.h"
#include "chatsrv.h"
#include "binddoc.h"
#include "chatdoc.h"
#include "ui.h"
#include "tabbar.h"
#include "ircproto.h"
#include "protsupp.h"

extern CChatApp theApp;

static CArray<CServerConnection*, CServerConnection*> s_connections;
static CServerConnection* s_current = nullptr;

LRESULT CConnectionTimers::WindowProc(UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_TIMER)
	{
		// The main window handles every timer; it does so for this connection.
		CConnectionScope scope(m_pConn);
		if (CWnd* main = AfxGetMainWnd())
			main->SendMessage(WM_TIMER, wParam, 0);
		return 0;
	}
	return CWnd::WindowProc(message, wParam, lParam);
}

CServerConnection::CServerConnection()
{
	m_sock = new CIrcSocket;
	m_proto = new CIrcProto;
	m_proto->m_pSock = m_sock;
	m_proto->m_doc = NULL;
	m_connector = new CChatServiceConnector;
	m_connector->SetServiceList(&theApp.m_listChatServices);
	m_timers.m_pConn = this;
	m_number = 1;
	for (int i = 0; i < s_connections.GetSize(); i++)
		m_number = max(m_number, s_connections[i]->m_number + 1);
}

CServerConnection::~CServerConnection()
{
	if (m_timers.GetSafeHwnd())
		m_timers.DestroyWindow();
	delete m_proto;
	if (m_sock->m_hSocket != INVALID_SOCKET)
		m_sock->Close();
	delete m_sock;
	delete m_connector;
}

CWnd* CServerConnection::TimerWindow()
{
	if (!m_timers.GetSafeHwnd())
		m_timers.CreateEx(0, AfxRegisterWndClass(0), _T(""), 0, 0, 0, 0, 0, HWND_MESSAGE, 0);
	return m_timers.GetSafeHwnd() ? static_cast<CWnd*>(&m_timers) : AfxGetMainWnd();
}

CString CServerConnection::NetworkName() const
{
	CString name = m_sock->NetworkName();
	if (!name.IsEmpty())
		return name;
	name = this == s_current ? theApp.m_strConnectedServer : m_connectedServer;
	if (name.IsEmpty() && m_connector->m_strSvc.GetLength())
	{
		// Still connecting: the server being tried.
		CChatService service(m_connector->m_strSvc);
		if (service.GetServer())
			name = service.GetServer();
	}
	const int colon = name.Find(':');
	if (colon > 0)
		name = name.Left(colon);
	return name;
}

CChatDoc* CServerConnection::StatusDoc() const
{
	POSITION pos = m_docs.GetHeadPosition();
	while (pos)
	{
		CChatDoc* doc = (CChatDoc*) m_docs.GetNext(pos);
		if (doc->m_bStatusView)
			return doc;
	}
	return NULL;
}

static void MoveMap(CMapStringToPtr& from, CMapStringToPtr& to)
{
	to.RemoveAll();
	POSITION pos = from.GetStartPosition();
	while (pos)
	{
		CString key;
		void* value;
		from.GetNextAssoc(pos, key, value);
		to.SetAt(key, value);
	}
	from.RemoveAll();
}

// The application object holds the current connection's state.
static void SaveState(CServerConnection* conn)
{
	conn->m_statusView = cui.m_pvStatusView;
	conn->m_connectedService = theApp.m_strConnectedService;
	conn->m_connectedServer = theApp.m_strConnectedServer;
	conn->m_myName = theApp.m_myName;
	conn->m_myNick = theApp.m_myNick;
	conn->m_myIdent = theApp.m_myIdent;
	conn->m_identLength = theApp.m_nMyIdentLength;
	conn->m_away = theApp.m_bAway;
	conn->m_awayMessage = theApp.m_strAwayMessage;
	MoveMap(theApp.m_ignores, conn->m_ignores);
}

static void LoadState(CServerConnection* conn)
{
	cui.m_pvStatusView = conn->m_statusView;
	cui.m_pvIrcProto = conn->m_proto;
	theApp.m_strConnectedService = conn->m_connectedService;
	theApp.m_strConnectedServer = conn->m_connectedServer;
	theApp.m_myName = conn->m_myName;
	theApp.m_myNick = conn->m_myNick;
	theApp.m_myIdent = conn->m_myIdent;
	theApp.m_nMyIdentLength = conn->m_identLength;
	theApp.m_bAway = conn->m_away;
	theApp.m_strAwayMessage = conn->m_awayMessage;
	MoveMap(conn->m_ignores, theApp.m_ignores);
}

CServerConnection* CurrentConnection()
{
	if (!s_current)
	{
		// The first connection starts from the application's own state.
		CServerConnection* conn = new CServerConnection;
		s_connections.Add(conn);
		s_current = conn;
		cui.m_pvIrcProto = conn->m_proto;
	}
	return s_current;
}

void SetCurrentConnection(CServerConnection* conn)
{
	CServerConnection* current = CurrentConnection();
	if (!conn || conn == current)
		return;
	SaveState(current);
	s_current = conn;
	LoadState(conn);
}

CServerConnection* NewConnection()
{
	CServerConnection* current = CurrentConnection();
	CServerConnection* conn = new CServerConnection;
	if (FAILED(conn->m_sock->HrInitAlloc(g_nDefaultIOBuff)))
	{
		delete conn;
		return NULL;
	}
	// The same person on another server: same name, nothing else yet.
	conn->m_myName = theApp.m_myName;
	conn->m_myNick = theApp.m_myNick;
	s_connections.Add(conn);
	SetCurrentConnection(conn);
	(void)current;
	return conn;
}

void DeleteConnection(CServerConnection* conn)
{
	if (!conn || s_connections.GetSize() < 2)
		return;
	if (conn == s_current)
		SetCurrentConnection(conn == s_connections[0] ? s_connections[1] : s_connections[0]);
	for (int i = 0; i < s_connections.GetSize(); i++)
		if (s_connections[i] == conn)
		{
			s_connections.RemoveAt(i);
			break;
		}
	delete conn;
}

void CloseConnection(CServerConnection* conn)
{
	if (!conn || s_connections.GetSize() < 2)
		return;
	SetCurrentConnection(conn);
	CPtrList docs;
	docs.AddTail(&conn->m_docs);
	POSITION pos = docs.GetHeadPosition();
	CTabBar* tabs = GetTabBar();
	while (pos)
	{
		CChatDoc* doc = (CChatDoc*) docs.GetNext(pos);
		doc->OnCloseDocument();
		// A frame drops its tab when hidden, not when destroyed, and closing
		// can re-add it: remove any tab left holding the closed window.
		for (int tab; tabs && (tab = tabs->FindTabNum(doc)) >= 0; )
			tabs->DelMDITab(tab);
	}
	DeleteConnection(conn);
}

int ConnectionCount()
{
	CurrentConnection();
	return (int)s_connections.GetSize();
}

CServerConnection* ConnectionAt(int index)
{
	CurrentConnection();
	return index >= 0 && index < s_connections.GetSize() ? s_connections[index] : NULL;
}

CServerConnection* ConnectionOfDoc(const CChatDoc* doc)
{
	return doc ? doc->m_pConn : NULL;
}

CServerConnection* ConnectionOfSocket(const CIrcSocket* sock)
{
	for (int i = 0; i < s_connections.GetSize(); i++)
		if (s_connections[i]->m_sock == sock)
			return s_connections[i];
	return NULL;
}

CServerConnection* ConnectionOfConnector(const CChatServiceConnector* connector)
{
	for (int i = 0; i < s_connections.GetSize(); i++)
		if (s_connections[i]->m_connector == connector)
			return s_connections[i];
	return NULL;
}

CIrcSocket& CurrentSocket() { return *CurrentConnection()->m_sock; }
CPtrList& CurrentDocs() { return CurrentConnection()->m_docs; }
CChatServiceConnector& CurrentConnector() { return *CurrentConnection()->m_connector; }
CWnd* ConnectionTimerWindow() { return CurrentConnection()->TimerWindow(); }

void GetAllDocs(CPtrList& docs)
{
	for (int i = 0; i < ConnectionCount(); i++)
		docs.AddTail(&ConnectionAt(i)->m_docs);
}

// The status window's tab carries the network's name, and so does the title.
void NetworkNamed(CServerConnection* conn)
{
	if (!conn)
		return;
	CString name = conn->NetworkName();
	CChatDoc* status = conn->StatusDoc();
	if (status && !name.IsEmpty() && status->GetTitle() != name)
		status->SetTitle(name);
	if (CFrameWnd* main = DYNAMIC_DOWNCAST(CFrameWnd, AfxGetMainWnd()))
		main->DelayUpdateFrameTitle();
}

CString FrameTitleFor(CDocument* document)
{
	CString app;
	app.LoadString(AFX_IDS_APP_TITLE);
	CChatDoc* doc = document && document->IsKindOf(RUNTIME_CLASS(CChatDoc)) ? static_cast<CChatDoc*>(document) : NULL;
	CServerConnection* conn = doc && doc->m_pConn ? doc->m_pConn : CurrentConnection();
	CString network;
	if (conn && conn->m_proto && conn->m_proto->GetConnectionStatus() != CX_DISCONNECTED)
		network = conn->NetworkName();
	CString room;
	if (doc)
		room = doc->m_bStatusView ? CString(_T("Status")) : doc->GetTitle();
	CString title = network.IsEmpty() ? app : network;
	if (!room.IsEmpty())
		title += _T(" - ") + room;
	return title;
}

CConnectionScope::CConnectionScope(CServerConnection* conn)
{
	m_previous = CurrentConnection();
	m_switched = conn && conn != m_previous;
	m_chatDoc = m_chatView = m_room = m_self = m_nicks = nullptr;
	if (!m_switched)
		return;
	m_chatDoc = cui.m_pvChatDoc;
	m_chatView = cui.m_pvChatView;
	m_room = currentRoom;
	m_self = g_puiSelf;
	m_nicks = g_mapNickToPtr;
	SetCurrentConnection(conn);
}

CConnectionScope::~CConnectionScope()
{
	if (!m_switched)
		return;
	SetCurrentConnection(m_previous);
	cui.m_pvChatDoc = m_chatDoc;
	cui.m_pvChatView = m_chatView;
	currentRoom = static_cast<CRoomInfo*>(m_room);
	g_puiSelf = static_cast<CUserInfo*>(m_self);
	g_mapNickToPtr = static_cast<CNCSMapStringToPtr*>(m_nicks);
}
