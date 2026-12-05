// conn.h: one connection for each server the client is on.
//
// The client was written for a single server: one socket (serverConn), one
// set of documents (g_docs), one status window, and the nickname, server and
// away state on the application object. Each server now has a
// CServerConnection holding all of that, and the rest of the code works on
// the *current* connection: the one whose network event is being handled,
// or else the one the active window belongs to. Switching connection moves
// that connection's state into the familiar globals and the previous one's
// state back into its own CServerConnection.
#pragma once

class CIrcSocket;
class CIrcProto;
class CChatServiceConnector;
class CChatDoc;
class CServerConnection;

// Owns the connection's timers, so two servers can each have one running.
class CConnectionTimers : public CWnd
{
public:
	CServerConnection* m_pConn = nullptr;
protected:
	virtual LRESULT WindowProc(UINT message, WPARAM wParam, LPARAM lParam);
};

class CServerConnection
{
public:
	CServerConnection();
	~CServerConnection();

	CIrcSocket*				m_sock;
	CIrcProto*				m_proto;		// server-level protocol (rooms have their own)
	CChatServiceConnector*	m_connector;
	CPtrList				m_docs;			// this server's rooms and status window
	CConnectionTimers		m_timers;
	int						m_number;		// 1 for the first connection, and so on
	BOOL					m_closeIfCancelled = FALSE;	// opened by New Connection, not yet connected

	// Held here while another connection is current.
	void*			m_statusView = nullptr;
	CString			m_connectedService, m_connectedServer;
	CString			m_myName, m_myNick, m_myIdent, m_awayMessage;
	short			m_identLength = 0;
	BOOL			m_away = FALSE;
	CMapStringToPtr	m_ignores;

	// The network's own name (ISUPPORT NETWORK=), else the server's name.
	CString	NetworkName() const;
	CWnd*	TimerWindow();
	CChatDoc* StatusDoc() const;
};

CServerConnection*	CurrentConnection();
void				SetCurrentConnection(CServerConnection* conn);
CServerConnection*	NewConnection();				// becomes current
void				DeleteConnection(CServerConnection* conn);
// Closes a server's windows and forgets it (never the last one).
void CloseConnection(CServerConnection* conn);
int					ConnectionCount();
CServerConnection*	ConnectionAt(int index);
CServerConnection*	ConnectionOfDoc(const CChatDoc* doc);
CServerConnection*	ConnectionOfSocket(const CIrcSocket* sock);
CServerConnection*	ConnectionOfConnector(const CChatServiceConnector* connector);
void				DeleteAllConnections();

CIrcSocket&				CurrentSocket();
CPtrList&				CurrentDocs();
CChatServiceConnector&	CurrentConnector();
CWnd*					ConnectionTimerWindow();	// the current connection's timers
void					GetAllDocs(CPtrList& docs);	// every server's windows
void					NetworkNamed(CServerConnection* conn);	// the server said its name

// The main window's title: "Network - room".
CString	FrameTitleFor(CDocument* doc);

// Makes a connection current for a block of code, then puts back the one
// that was current (and the room it was working on).
class CConnectionScope
{
public:
	explicit CConnectionScope(CServerConnection* conn);
	~CConnectionScope();
private:
	CServerConnection*	m_previous;
	bool				m_switched;
	void*				m_chatDoc;
	void*				m_chatView;
	void*				m_room;
	void*				m_self;
	void*				m_nicks;
};

// The single-server names the code was written with, now meaning the
// current connection's.
#define serverConn		(CurrentSocket())
#define g_docs			(CurrentDocs())
