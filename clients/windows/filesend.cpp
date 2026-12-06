// filesend.cpp : implementation file
//

#include "stdafx.h"
#include "chat.h"
#include "filesend.h"
#include <winsock.h>	// for inet_addr, etc...
#include "Process.H"
#include "UserInfo.H"
#include "ChatProt.H"
#include "UI.H"
#include "cderr.h"
#include <limits.h>
#include "protsupp.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

extern CChatApp theApp;

#define WM_STATCHANGE	(WM_USER + 1)
#define WP_CONNECTED		1
#define WP_FILESENT			2
#define WP_BYTESSENT		3
#define WP_CONNECTFAILED	4
#define WP_TIMEOUT			5

#define ACCEPT_TIMEOUT		120000
#define RECV_TIMEOUT		60000
#define POSTLIMIT			100

/////////////////////////////////////////////////////////////////////////////
// CFileProgress dialog


CFileProgress::CFileProgress(CWnd* pParent /*=NULL*/)
	: CDialog(CFileProgress::IDD, pParent)
{
	//{{AFX_DATA_INIT(CFileProgress)
	m_bytesSent = _T("");
	m_bytesTotal = _T("");
	m_strStatus = _T("");
	m_strXferredLabel = _T("");
	//}}AFX_DATA_INIT
	m_fileTX = NULL;
}

CFileProgress::~CFileProgress() {
	delete m_fileTX;
}


void CFileProgress::DoDataExchange(CDataExchange* pDX)
{
	CDialog::DoDataExchange(pDX);
	//{{AFX_DATA_MAP(CFileProgress)
	DDX_Control(pDX, IDC_FILEPROGRESS, m_fileProgress);
	DDX_Text(pDX, IDC_BYTES_SENT, m_bytesSent);
	DDX_Text(pDX, IDC_BYTES_TOTAL, m_bytesTotal);
	DDX_Text(pDX, IDC_CX_STATUS, m_strStatus);
	DDX_Text(pDX, IDC_STATIC_NXFERRED, m_strXferredLabel);
	//}}AFX_DATA_MAP
}


BEGIN_MESSAGE_MAP(CFileProgress, CDialog)
	//{{AFX_MSG_MAP(CFileProgress)
	//}}AFX_MSG_MAP
	ON_MESSAGE(WM_STATCHANGE, OnStatChange)
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////
// CFileProgress message handlers

static CPtrArray fileSendStore;			// array of CProgressFiles yet to be reclaimed

void CleanupFileProgressStore(BOOL bIncludeShowing) {
	int upper = fileSendStore.GetUpperBound();
	for (int i = 0; i <= upper; i++) {
		CFileProgress *fprog = (CFileProgress *) fileSendStore[i];
		if (fprog && (bIncludeShowing || !fprog->m_hWnd || !fprog->IsWindowVisible()) && InterlockedCompareExchange(&fprog->m_fileTX->workerActive, 0, 0) == 0) {
			delete fprog;
			fileSendStore[i] = NULL;
			TRACE("Cleaning up 1 file progress window\n");
		}
	}
}

void AddToFileProgressStore(CFileProgress *fprog) {
	CleanupFileProgressStore(FALSE);		// don't buildup resources -- reclaim old unused ones
	fileSendStore.Add(fprog);
}

#if 0
void QuoteFileName(CString &fileName) {
	int index;
	while ((index = fileName.Find(' ')) >= 0)
		fileName.SetAt(index, '?');
}

void UnQuoteFileName(CString &fileName) {
	int index;
	while ((index = fileName.Find('?')) >= 0)
		fileName.SetAt(index, ' ');
}
#endif

BOOL FillInFilter(CFileDialog &dlg, char *buff, UINT buffSize) {
	CString filter;
	filter.LoadString(IDS_ALL_FILES);
	if (strlen(filter) < buffSize - 1) {
		strcpy(buff, filter);
		char *bptr = buff;
		while (*bptr) {
			if (*bptr == '\n') *bptr = '\0';
			bptr++;
		}
		dlg.m_ofn.lpstrFilter = buff;
		dlg.m_ofn.nFilterIndex = 1;
		return TRUE;
	} else return FALSE;
}

static unsigned short lastPort = 7011;

static BOOL TransferCancelled(FILETXINFO* transfer) {
	return InterlockedCompareExchange(&transfer->bCancel, 0, 0) != 0;
}

// Wait on socket readiness in bounded intervals so cancellation stays responsive.
static BOOL WaitForSocket(FILETXINFO* transfer, SOCKET sock, BOOL writing, DWORD start, DWORD limit) {
	while (!TransferCancelled(transfer)) {
		DWORD elapsed = GetTickCount() - start;
		if (elapsed >= limit) {
			transfer->timedOut = TRUE;
			return FALSE;
		}
		DWORD slice = min(limit - elapsed, 200UL);
		timeval timeout = {0, (long)slice * 1000};
		fd_set ready, errors;
		FD_ZERO(&ready);
		FD_ZERO(&errors);
		FD_SET(sock, &ready);
		FD_SET(sock, &errors);
		int count = select(0, writing ? NULL : &ready, writing ? &ready : NULL, &errors, &timeout);
		if (count == SOCKET_ERROR && WSAGetLastError() != WSAEINTR) return FALSE;
		if (count > 0) return !FD_ISSET(sock, &errors);
	}
	return FALSE;
}

static BOOL TransferBytes(FILETXINFO* transfer, SOCKET sock, char* data, int length, BOOL writing, DWORD start = GetTickCount()) {
	while (length > 0 && WaitForSocket(transfer, sock, writing, start, RECV_TIMEOUT)) {
		int count = writing ? send(sock, data, length, 0) : recv(sock, data, length, 0);
		if (count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) continue;
		if (count <= 0) return FALSE;
		length -= count;
		data += count;
	}
	return length == 0;
}

static void StartTransfer(FILETXINFO* transfer, void (__cdecl *worker)(void*)) {
	InterlockedExchange(&transfer->workerActive, 1);
	if (_beginthread(worker, 0, transfer) == (uintptr_t)-1L) {
		if (transfer->hFile != INVALID_HANDLE_VALUE) CloseHandle(transfer->hFile);
		::PostMessage(transfer->progHwnd, WM_STATCHANGE, WP_CONNECTFAILED, 0);
		InterlockedExchange(&transfer->workerActive, 0);
	}
}

static BOOL ParseUnsigned(const char* token, unsigned long maximum, unsigned long& value) {
	if (!token || !*token) return FALSE;
	value = 0;
	for (; *token; ++token) {
		if (*token < '0' || *token > '9') return FALSE;
		unsigned long digit = *token - '0';
		if (value > (maximum - digit) / 10) return FALSE;
		value = value * 10 + digit;
	}
	return TRUE;
}

bool dcc::offeredSize(HANDLE file, LONGLONG& size) {
	LARGE_INTEGER length;
	if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0) return false;
	size = length.QuadPart;
	return true;
}

bool dcc::parseSize(const char* text, LONGLONG& size) {
	LONGLONG value = 0;
	if (!text || !*text) return false;
	for (; *text; ++text) {
		if (*text < '0' || *text > '9') return false;
		int digit = *text - '0';
		if (value > (LLONG_MAX - digit) / 10) return false;
		value = value * 10 + digit;
	}
	if (!value) return false;
	size = value;
	return true;
}

CString dcc::sendOffer(const char* quotedFile, DWORD host, unsigned short port, LONGLONG size) {
	CString offer;
	offer.Format("\001DCC SEND %s %lu %u %lld\001", quotedFile, host, static_cast<unsigned>(port), size);
	return offer;
}

bool dcc::acknowledge(DWORD wireCount, LONGLONG sent, LONGLONG& confirmed) {
	// Only one 8192-byte block can be outstanding. Unsigned subtraction
	// recovers a partial or complete acknowledgement even across 0xffffffff.
	DWORD advance = wireCount - static_cast<DWORD>(confirmed);
	if (advance > sent - confirmed) return false;
	confirmed += advance;
	return true;
}

static void PublishProgress(FILETXINFO* transfer, LONGLONG bytes) {
	InterlockedExchange64(&transfer->bytesTransferred, bytes);
	if (transfer->progHwnd)
		::PostMessage(transfer->progHwnd, WM_STATCHANGE, WP_BYTESSENT, 0);
}

void CRoomInfo::ChatSendFile(CUserInfo *pui) {
	if (pui && !pui->IsDeparted()) {
		TRACE("Got to send file\n");
		CFileDialog dlg(TRUE);
		dlg.m_ofn.Flags |= OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
		CString strTitle;
		strTitle.LoadString(IDS_TITLE_FILEDLG_SEND);
		VERIFY(ReplaceToken(strTitle, CString("%1"), pui->GetScreenName()));
		dlg.m_ofn.lpstrTitle = strTitle;
		char buff[50];
		VERIFY(FillInFilter(dlg, buff, sizeof(buff)));
		if (theApp.DoModalDlg(&dlg) == IDOK) {
			FILETXINFO *fileTX = new FILETXINFO;
			ZeroMemory (fileTX, sizeof(*fileTX));
			fileTX->hFile = INVALID_HANDLE_VALUE;
			fileTX->port = lastPort++;
			if (!lastPort) lastPort = 7011;
			TRACE("Send %s\n", dlg.GetPathName());
#if 0
			char hostname[100];
			if (gethostname(hostname, sizeof(hostname))) return;
			struct hostent *h2 = gethostbyname(hostname);
			if (!h2 || h2->h_length < 1 || !h2->h_addr_list[0]) return;
			long hostID = *((long *) h2->h_addr_list[0]);
			hostID = ntohl(hostID);
#endif
			long GetMyIP(), hostID;
			if ((hostID = GetMyIP()) == 0) { delete fileTX; return; }

			if (dlg.GetPathName().GetLength() >= MAX_PATH) { delete fileTX; return; }
			strcpy(fileTX->pathName, dlg.GetPathName());
			// ShankuN 04/29/98 - Open the file now, to prevent sharing problems.
			fileTX->hFile = ::CreateFile (fileTX->pathName,
									GENERIC_READ, FILE_SHARE_READ,
									NULL, OPEN_EXISTING,
									FILE_FLAG_SEQUENTIAL_SCAN,
									NULL);
			if (fileTX->hFile == INVALID_HANDLE_VALUE) { delete fileTX; return; }

			if (!dcc::offeredSize(fileTX->hFile, fileTX->fileSize)) {
				CloseHandle(fileTX->hFile);
				delete fileTX;
				return;
			}
			CString strQuotedFile = GetFileNameFromFileDialog (dlg);
			const char *szQuotedFile = strQuotedFile;
			BOOL bNeedFree = CTCPQuoteString(&szQuotedFile);
			CString offer = dcc::sendOffer(szQuotedFile, static_cast<DWORD>(hostID), fileTX->port, fileTX->fileSize);
			if (bNeedFree) free((void *) szQuotedFile);
			if (!bChatSendPrivMesg(pui->GetName(), NULL, offer)) {
				CloseHandle(fileTX->hFile);
				delete fileTX;
				return;
			}

			CFileProgress *progDlg = fileTX->progDlg = new CFileProgress;
			progDlg->m_fileTX = fileTX;
			progDlg->m_bytesTotal.Format("%lld", fileTX->fileSize);
			progDlg->m_strOtherGuy = pui->GetScreenName();
			progDlg->m_strFileName = GetFileNameFromFileDialog (dlg);
			progDlg->m_strStatus.LoadString(IDS_AWAITING_ACCEPT);
			progDlg->m_strXferredLabel.LoadString(IDS_BYTES_SENT);
			progDlg->m_bSending = TRUE;
			VERIFY(ReplaceToken(progDlg->m_strStatus, CString("%1"), progDlg->m_strOtherGuy));
			VERIFY(progDlg->Create(IDD_FILE_TRANSFER));
			::SendMessage(progDlg->m_hWnd, WM_STATCHANGE, WP_BYTESSENT, 0); // sets up title & bytes sent
			progDlg->ShowWindow(SW_SHOWNORMAL);
			fileTX->progHwnd = progDlg->m_hWnd;
			fileTX->bCancel = FALSE;
			AddToFileProgressStore(progDlg);

			void _cdecl SendFileThread (void *);
			StartTransfer(fileTX, SendFileThread);
		}
	}
}

void _cdecl SendFileThread(void *arg) {
	FILETXINFO* transfer = (FILETXINFO*)arg;
	SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
	SOCKET peer = INVALID_SOCKET;
	unsigned long nonblocking = 1;
	sockaddr_in address = {};
	address.sin_family = AF_INET;
	address.sin_port = htons(transfer->port);
	address.sin_addr.s_addr = INADDR_ANY;
	LONGLONG total = 0, confirmed = 0;
	DWORD lastPosted = 0;
	BOOL complete = FALSE;

	if (listener != INVALID_SOCKET &&
			bind(listener, (sockaddr*)&address, sizeof(address)) == 0 &&
			listen(listener, 1) == 0 && ioctlsocket(listener, FIONBIO, &nonblocking) == 0 &&
			WaitForSocket(transfer, listener, FALSE, GetTickCount(), ACCEPT_TIMEOUT)) {
		peer = accept(listener, NULL, NULL);
	}
	if (listener != INVALID_SOCKET) closesocket(listener);
	if (peer != INVALID_SOCKET && ioctlsocket(peer, FIONBIO, &nonblocking) == 0) {
		::PostMessage(transfer->progHwnd, WM_STATCHANGE, WP_CONNECTED, 0);
		char buffer[8192];
		while (!TransferCancelled(transfer) && total < transfer->fileSize) {
			DWORD bytes = 0;
			DWORD capacity = static_cast<DWORD>(min(static_cast<LONGLONG>(sizeof(buffer)), transfer->fileSize - total));
			if (!ReadFile(transfer->hFile, buffer, capacity, &bytes, NULL) || !bytes) break;
			if (!TransferBytes(transfer, peer, buffer, bytes, TRUE)) break;
			total += bytes;
			DWORD started = GetTickCount();
			do {
				DWORD wire = 0;
				if (!TransferBytes(transfer, peer, (char*)&wire, sizeof(wire), FALSE, started)) goto finished;
				if (!dcc::acknowledge(ntohl(wire), total, confirmed)) goto finished;
			} while (confirmed < total);
			DWORD now = GetTickCount();
			if (now - lastPosted >= POSTLIMIT || total == transfer->fileSize) {
				PublishProgress(transfer, total);
				lastPosted = now;
			}
		}
		complete = total == transfer->fileSize && !TransferCancelled(transfer);
	}
finished:
	if (peer != INVALID_SOCKET) closesocket(peer);
	CloseHandle(transfer->hFile);
	::PostMessage(transfer->progHwnd, WM_STATCHANGE, complete ? WP_FILESENT : (transfer->timedOut ? WP_TIMEOUT : WP_CONNECTFAILED), 0);
	InterlockedExchange(&transfer->workerActive, 0);
}

#define FILE_RECEIVE_DLG_LIMIT 4

void ChatReceiveFile(CUserInfo *pui, char *mesg) {
	static int iDlgCount = 0;		// poor man's critical section
	if (!theApp.m_bAllowFileTX || !bCanViewUnrated()) return;

	LONGLONG fileSize;
	CString strSize;
	const char *arg = GetToken(mesg, &mesg, "\x01");
	if (!arg || stricmp(arg, "SEND")!=0) return;	// can't handle DCC Chat yet, just ignore for now
	arg = GetToken(mesg, &mesg, "\x01");
	if (!arg) return;
	BOOL bNeedFree = CTCPUnQuoteString(&arg);
	CString strFileName = arg;
	if (bNeedFree) free((void *)arg);
	arg = GetToken(mesg, &mesg, "\x01");
	if (!arg) return;
	unsigned long address, port;
	if (!ParseUnsigned(arg, ULONG_MAX, address) || !address) return;
	arg = GetToken(mesg, &mesg, "\x01");
	if (!ParseUnsigned(arg, 65535, port) || !port) return;
	char* sizeStart = NULL;
	arg = GetToken(mesg, &mesg, "\x01", &sizeStart);
	if (!arg) {
		fileSize = -1;
		strSize.LoadString(IDS_FILESIZE_UNKNOWN);
	}
	else {
		if (static_cast<size_t>(mesg - sizeStart) != strlen(arg) || !dcc::parseSize(arg, fileSize)) return;
		strSize.LoadString(IDS_FILESIZE_FORMAT);
		CString strNum;
		strNum.Format("%lld", fileSize);
		VERIFY(ReplaceToken(strSize, CString("%1"), strNum));
	}

	CString caption;
	caption.LoadString(IDS_ACCEPT_FILE_MESG);
	VERIFY(ReplaceToken(caption, CString("%1"), pui->GetScreenName()));
	VERIFY(ReplaceToken(caption, CString("%2"), strFileName));
	VERIFY(ReplaceToken(caption, CString("%3"), strSize));

	if (iDlgCount++ < FILE_RECEIVE_DLG_LIMIT && AfxMessageBox(caption, MB_YESNO) == IDYES) {
		CFileDialog dlg(FALSE, NULL, NULL, OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT);
		// A peer supplies a display name. The user chooses the destination.
		int separator = max(strFileName.ReverseFind('\\'), strFileName.ReverseFind('/'));
		strFileName = strFileName.Mid(separator + 1);
		if (strFileName.Find(':') >= 0 || strFileName == "." || strFileName == "..") strFileName.Empty();
		CString strTitle;
		strTitle.LoadString(IDS_TITLE_FILEDLG_RCV);
		VERIFY(ReplaceToken(strTitle, CString("%1"), pui->GetScreenName()));
		dlg.m_ofn.lpstrTitle = strTitle;
		strncpy(dlg.m_ofn.lpstrFile, strFileName, dlg.m_ofn.nMaxFile);
		dlg.m_ofn.lpstrFile[dlg.m_ofn.nMaxFile-1] = '\0';
		dlg.m_ofn.lpstrInitialDir = theApp.m_strFileTXDir;
		char oldDir[MAX_PATH], newDir[MAX_PATH];
		GetCurrentDirectory(MAX_PATH, oldDir);
		char buff[50];
		VERIFY(FillInFilter(dlg, buff, sizeof(buff)));
		int rval = theApp.DoModalDlg(&dlg);
		if (rval == IDCANCEL && CommDlgExtendedError() == FNERR_INVALIDFILENAME) { // bad filename can yield an error *before* file dialog is shown
			dlg.m_ofn.lpstrFile[0] = '\0';
			rval = theApp.DoModalDlg(&dlg);
		}
		if (rval == IDOK && dlg.GetPathName().GetLength() < MAX_PATH) {
			FILETXINFO *fileTX = new FILETXINFO;
			ZeroMemory(fileTX, sizeof(*fileTX));
			fileTX->hFile = INVALID_HANDLE_VALUE;
			fileTX->port = (unsigned short)port;
			fileTX->hostAddr = address;
			fileTX->replaceExisting = GetFileAttributes(dlg.GetPathName()) != INVALID_FILE_ATTRIBUTES;
			strcpy(fileTX->pathName, dlg.GetPathName());
			fileTX->fileSize = fileSize;
			void _cdecl ReceiveFileThread (void *);

			CFileProgress *progDlg = fileTX->progDlg = new CFileProgress;
			if (fileSize >= 0) progDlg->m_bytesTotal.Format("%lld", fileSize);
			else progDlg->m_bytesTotal = strSize;  // "file unknown" or something similar
			progDlg->m_strOtherGuy = pui->GetScreenName();
			progDlg->m_strFileName = GetFileNameFromFileDialog (dlg);
			progDlg->m_strStatus.LoadString(IDS_FILE_CONNECTING);
			progDlg->m_strXferredLabel.LoadString(IDS_BYTES_RECEIVED);
			progDlg->m_fileTX = fileTX;
			progDlg->m_bSending = FALSE;
			VERIFY(ReplaceToken(progDlg->m_strStatus, CString("%1"), progDlg->m_strOtherGuy));
			VERIFY(progDlg->Create(IDD_FILE_TRANSFER));
			::SendMessage(progDlg->m_hWnd, WM_STATCHANGE, WP_BYTESSENT, 0); // sets up title & bytes sent
			if (fileSize <= 0)  // disable file progress indicator if we don't file size
				progDlg->GetDlgItem(IDC_FILEPROGRESS)->EnableWindow(FALSE);
			progDlg->ShowWindow(SW_SHOWNORMAL);
			fileTX->progHwnd = progDlg->m_hWnd;
			fileTX->bCancel = FALSE;
			AddToFileProgressStore(progDlg);
			StartTransfer(fileTX, ReceiveFileThread);
			if (GetCurrentDirectory(sizeof(newDir), newDir))
				theApp.m_strFileTXDir = newDir;
			SetCurrentDirectory(oldDir);
		}
	}
	iDlgCount--;
}

// Create an exclusive sibling so a failed transfer never truncates the destination.
static HANDLE CreateStagingFile(const char* destination, CString& staging) {
	GUID id;
	if (FAILED(CoCreateGuid(&id))) return INVALID_HANDLE_VALUE;
	CString path(destination), leaf;
	int separator = path.ReverseFind('\\');
	if (separator < 0) return INVALID_HANDLE_VALUE;
	leaf.Format("cc-%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x.tmp", id.Data1, id.Data2, id.Data3,
				id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
	staging = path.Left(separator + 1) + leaf;
	return CreateFile(staging, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
}

static BOOL ReceiveContents(FILETXINFO* transfer, SOCKET sock, HANDLE output) {
	char buffer[8192];
	const BOOL knownSize = transfer->fileSize >= 0;
	LONGLONG total = 0;
	DWORD lastPosted = 0;
	while (!TransferCancelled(transfer)) {
		if (knownSize && total == transfer->fileSize) return TRUE;
		int capacity = knownSize ? static_cast<int>(min(static_cast<LONGLONG>(sizeof(buffer)), transfer->fileSize - total)) : sizeof(buffer);
		if (!WaitForSocket(transfer, sock, FALSE, GetTickCount(), RECV_TIMEOUT)) return FALSE;
		int bytes = recv(sock, buffer, capacity, 0);
		if (bytes == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) continue;
		if (!bytes) {
			if (!knownSize) PublishProgress(transfer, total);
			return !knownSize;
		}
		if (bytes < 0 || bytes > LLONG_MAX - total) return FALSE;
		DWORD written = 0;
		if (!WriteFile(output, buffer, bytes, &written, NULL) || written != (DWORD)bytes) return FALSE;
		total += bytes;
		DWORD ack = htonl(static_cast<DWORD>(total));
		if (!TransferBytes(transfer, sock, (char*)&ack, sizeof(ack), TRUE)) return FALSE;
		DWORD now = GetTickCount();
		if (now - lastPosted >= POSTLIMIT || total == transfer->fileSize) {
			PublishProgress(transfer, total);
			lastPosted = now;
		}
	}
	return FALSE;
}

void _cdecl ReceiveFileThread(void *arg) {
	FILETXINFO* transfer = (FILETXINFO*)arg;
	SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
	unsigned long nonblocking = 1;
	sockaddr_in address = {};
	address.sin_family = AF_INET;
	address.sin_port = htons(transfer->port);
	address.sin_addr.s_addr = htonl(transfer->hostAddr);
	BOOL complete = FALSE;
	if (sock != INVALID_SOCKET && ioctlsocket(sock, FIONBIO, &nonblocking) == 0) {
		int connected = connect(sock, (sockaddr*)&address, sizeof(address));
		if (connected == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK &&
				WaitForSocket(transfer, sock, TRUE, GetTickCount(), RECV_TIMEOUT)) {
			int status = 0, length = sizeof(status);
			if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char*)&status, &length) == 0 && !status) connected = 0;
		}
		if (connected == 0) {
			::PostMessage(transfer->progHwnd, WM_STATCHANGE, WP_CONNECTED, 0);
			CString staging;
			HANDLE output = CreateStagingFile(transfer->pathName, staging);
			if (output != INVALID_HANDLE_VALUE) {
				complete = ReceiveContents(transfer, sock, output) && FlushFileBuffers(output);
				if (!CloseHandle(output)) complete = FALSE;
				if (complete && !TransferCancelled(transfer)) {
					DWORD flags = MOVEFILE_WRITE_THROUGH;
					if (transfer->replaceExisting) flags |= MOVEFILE_REPLACE_EXISTING;
					complete = MoveFileEx(staging, transfer->pathName, flags);
				} else complete = FALSE;
				if (!complete) DeleteFile(staging);
			}
		}
	}
	if (sock != INVALID_SOCKET) closesocket(sock);
	::PostMessage(transfer->progHwnd, WM_STATCHANGE, complete ? WP_FILESENT : (transfer->timedOut ? WP_TIMEOUT : WP_CONNECTFAILED), 0);
	InterlockedExchange(&transfer->workerActive, 0);
}

#define MAXPOS	100

LRESULT CFileProgress::OnStatChange(WPARAM wParam, LPARAM) {
	CString mesg;
	switch (wParam) {
		case WP_CONNECTED:
			mesg.LoadString(IDS_FILE_CONNECT);
			GetDlgItem(IDC_CX_STATUS)->SetWindowText(mesg);
			break;
		case WP_FILESENT:
			mesg.LoadString(m_bSending ? IDS_FILE_SENT : IDS_FILE_RECEIVED);
			GetDlgItem(IDC_CX_STATUS)->SetWindowText(mesg);
			break;
		case WP_CONNECTFAILED:
			mesg.LoadString(IDS_CONNECTION_FAILED);
			GetDlgItem(IDC_CX_STATUS)->SetWindowText(mesg);
			break;
		case WP_TIMEOUT:
			mesg.LoadString(IDS_FILETIMEOUT);
			GetDlgItem(IDC_CX_STATUS)->SetWindowText(mesg);
			break;
		case WP_BYTESSENT:
			LONGLONG bytes = InterlockedCompareExchange64(&m_fileTX->bytesTransferred, 0, 0);
			mesg.Format("%lld", bytes);
			GetDlgItem(IDC_BYTES_SENT)->SetWindowText(mesg);
			if (m_fileTX->fileSize > 0) {
				int pos = bytes >= m_fileTX->fileSize ? MAXPOS :
					min(MAXPOS - 1, static_cast<int>(MAXPOS * static_cast<double>(bytes) / m_fileTX->fileSize));
				CProgressCtrl *progCtrl = (CProgressCtrl *)GetDlgItem(IDC_FILEPROGRESS);
				progCtrl->SetPos(pos);
				mesg.LoadString(m_bSending ? IDS_FILESEND_TITLE : IDS_FILEGET_TITLE);
				CString strPercent;
				strPercent.Format("%d", pos);
				VERIFY(ReplaceToken(mesg, CString("%1"), strPercent));
				VERIFY(ReplaceToken(mesg, CString("%2"), m_strFileName));
				VERIFY(ReplaceToken(mesg, CString("%3"), m_strOtherGuy));
				SetWindowText(mesg);
			}
			break;
	}
	return 0;
}


BOOL 
CFileProgress::OnInitDialog()
{
	BOOL b = CDialog::OnInitDialog ();

	// Need to modify the system menu, to remove Size and Maximize entries.

	CMenu * pSysMenu = GetSystemMenu (FALSE);	// Get copy of existing menu.
	if (pSysMenu != NULL)
	{
		pSysMenu->DeleteMenu (SC_SIZE, MF_BYCOMMAND);
		pSysMenu->DeleteMenu (SC_MAXIMIZE, MF_BYCOMMAND);
	}

	return b;
}

void CFileProgress::OnCancel() 
{
	InterlockedExchange(&m_fileTX->bCancel, TRUE);
	
	CDialog::OnCancel();
}
