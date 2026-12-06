#include "stdafx.h"
#include "resource.h"
#include "filesend.h"
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <initializer_list>
#include <winioctl.h>

extern void __cdecl SendFileThread(void *);
extern void __cdecl ReceiveFileThread(void *);
static int checks = 0;
static void check(bool ok, const char *reason) {
    ++checks;
    if (!ok) { fprintf(stderr, "Failed: %s (Win32 %lu, Winsock %d)\n", reason, GetLastError(), WSAGetLastError()); exit(1); }
}
static SOCKET listener(unsigned short *port) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(sock, (sockaddr*)&addr, sizeof(addr)) == 0, "bind");
    int len = sizeof(addr);
    check(getsockname(sock, (sockaddr*)&addr, &len) == 0, "getsockname");
    *port = ntohs(addr.sin_port);
    check(listen(sock, 1) == 0, "listen");
    return sock;
}
static DWORD WINAPI receive_thread(void *p) { ReceiveFileThread(p); return 0; }
static DWORD WINAPI send_thread(void *p) { SendFileThread(p); return 0; }
static void write_file(const char *path, const char *data) {
    FILE *f = fopen(path, "wb");
    check(f && fwrite(data, 1, strlen(data), f) == strlen(data) && fclose(f) == 0, "write test fixture");
}
static void check_file(const char *path, const char *data) {
    char bytes[64] = {};
    FILE *f = fopen(path, "rb");
    check(f && fread(bytes, 1, sizeof(bytes), f) == strlen(data) && !memcmp(bytes, data, strlen(data)), "file contents");
    fclose(f);
}
static void receive_case(LONGLONG declared, const char *data, const char *expected, bool overwrite) {
    FILETXINFO transfer = {};
    transfer.hostAddr = INADDR_LOOPBACK;
    transfer.hFile = INVALID_HANDLE_VALUE;
    transfer.fileSize = declared;
    transfer.replaceExisting = overwrite;
    check(GetFullPathNameA("dcc-receive-fixture.bin", MAX_PATH, transfer.pathName, NULL) > 0, "absolute path");
    write_file(transfer.pathName, "old");
    SOCKET entry = listener(&transfer.port);
    HANDLE thread = CreateThread(NULL, 0, receive_thread, &transfer, 0, NULL);
    SOCKET peer = accept(entry, NULL, NULL);
    check(peer != INVALID_SOCKET, "accept receive worker");
    check(send(peer, data, (int)strlen(data), 0) == (int)strlen(data), "peer send");
    shutdown(peer, SD_SEND);
    char ack[4] = {};
    int n = 0;
    while (n < 4) {
        int count = recv(peer, ack+n, 4-n, 0);
        check(count > 0, "receive acknowledgement");
        n += count;
    }
    DWORD acked = 0;
    memcpy(&acked, ack, sizeof(acked));
    check(ntohl(acked) == strlen(data), "acknowledged bytes");
    check(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0, "receive worker exits");
    check_file(transfer.pathName, expected);
    closesocket(peer);
    closesocket(entry);
    CloseHandle(thread);
}
static SOCKET connect_sender(unsigned short port) {
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    SOCKET peer = INVALID_SOCKET;
    for (int i = 0; i < 100; ++i) {
        peer = socket(AF_INET, SOCK_STREAM, 0);
        if (!connect(peer, (sockaddr*)&addr, sizeof(addr))) break;
        closesocket(peer); peer = INVALID_SOCKET; Sleep(20);
    }
    check(peer != INVALID_SOCKET, "connect to sender");
    return peer;
}

static void send_case() {
    FILETXINFO transfer = {};
    SOCKET reserve = listener(&transfer.port);
    closesocket(reserve);
    transfer.fileSize = 4;
    write_file("dcc-send-fixture.bin", "DATA");
    transfer.hFile = CreateFileA("dcc-send-fixture.bin", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE thread = CreateThread(NULL, 0, send_thread, &transfer, 0, NULL);
    SOCKET peer = connect_sender(transfer.port);
    char data[4] = {};
    int n = 0;
    while (n < 4) {
        int count = recv(peer, data+n, 4-n, 0);
        check(count > 0, "receive file data");
        n += count;
    }
    check(!memcmp(data, "DATA", 4), "sender bytes");
    DWORD ack = htonl(4);
    for (int i = 0; i < 4; ++i) {
        check(send(peer, ((char*)&ack)+i, 1, 0) == 1, "send fragmented acknowledgement");
        Sleep(30);
    }
    check(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0, "sender handles fragmented acknowledgement");
    CloseHandle(thread); closesocket(peer);
}
static void boundary_cases() {
    const LONGLONG wrap = 1LL << 32;
    LONGLONG count = 0;
    check(dcc::parseSize("1", count) && count == 1, "minimum offer");
    check(dcc::parseSize("2147483648", count) && count == wrap / 2, "signed 32-bit boundary");
    check(dcc::parseSize("4294967296", count) && count == wrap, "first ACK rollover");
    check(dcc::parseSize("9223372036854775807", count) && count == LLONG_MAX, "maximum offer");
    for (const char* invalid : {"", "0", "-1", "+1", " 1", "8x", "9223372036854775808"})
        check(!dcc::parseSize(invalid, count), "invalid size");
    check(dcc::sendOffer("file", 2130706433, 7011, wrap + 257) ==
        "\001DCC SEND file 2130706433 7011 4294967553\001", "offer uses full decimal size");
    check(dcc::sendOffer("file", 2130706433, 7011, 4) ==
        "\001DCC SEND file 2130706433 7011 4\001", "classic offer");
    for (LONGLONG boundary : {wrap, wrap * 2, LLONG_MAX - 0xffffffffLL}) {
        count = boundary - 9;
        check(dcc::acknowledge(0xfffffff7, boundary + 9, count) && count == boundary - 9, "duplicate ACK");
        check(!dcc::acknowledge(0xfffffff6, boundary + 9, count) && count == boundary - 9, "stale ACK");
        check(!dcc::acknowledge(10, boundary + 9, count) && count == boundary - 9, "ACK beyond send window");
        check(dcc::acknowledge(0xfffffffe, boundary + 9, count) && count == boundary - 2, "partial ACK");
        check(dcc::acknowledge(0, boundary + 9, count) && count == boundary, "zero ACK after rollover");
        check(dcc::acknowledge(9, boundary + 9, count) && count == boundary + 9, "post-rollover ACK");
    }
}

static const LONGLONG largeSize = (1LL << 32) + 257;
static const LONGLONG markers[] = {0, (1LL << 31) - 1, 1LL << 31,
    (1LL << 32) - 1, 1LL << 32, largeSize - 1};

static char marker_byte(int i) { return static_cast<char>('A' + i); }

static void expected_bytes(LONGLONG offset, char* buffer, int count) {
    memset(buffer, 0, count);
    for (int i = 0; i < _countof(markers); ++i)
        if (markers[i] >= offset && markers[i] < offset + count)
            buffer[static_cast<size_t>(markers[i] - offset)] = marker_byte(i);
}

static HANDLE sparse_source() {
    HANDLE file = CreateFileA("dcc-large-source.bin", GENERIC_READ | GENERIC_WRITE, 0,
        NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    check(file != INVALID_HANDLE_VALUE, "create large source");
    DWORD returned = 0;
    check(DeviceIoControl(file, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &returned, NULL) != 0, "mark source sparse");
    for (int i = 0; i < _countof(markers); ++i) {
        LARGE_INTEGER at;
        at.QuadPart = markers[i];
        char value = marker_byte(i);
        check(SetFilePointerEx(file, at, NULL, FILE_BEGIN) &&
              WriteFile(file, &value, 1, &returned, NULL) && returned == 1, "write sparse marker");
    }
    LARGE_INTEGER start = {};
    check(SetFilePointerEx(file, start, NULL, FILE_BEGIN) != 0, "rewind source");
    return file;
}

static void bound_socket(SOCKET peer) {
    DWORD milliseconds = 60000;
    for (int option : {SO_SNDTIMEO, SO_RCVTIMEO})
        check(setsockopt(peer, SOL_SOCKET, option, (const char*)&milliseconds, sizeof(milliseconds)) == 0, "bound peer I/O");
}

static void socket_bytes(SOCKET peer, char* buffer, int length, bool writing) {
    while (length > 0) {
        int bytes = writing ? send(peer, buffer, length, 0) : recv(peer, buffer, length, 0);
        if (bytes <= 0) check(false, "complete peer stream");
        buffer += bytes;
        length -= bytes;
    }
}

static void large_send_case() {
    FILETXINFO transfer = {};
    transfer.hFile = sparse_source();
    check(dcc::offeredSize(transfer.hFile, transfer.fileSize) && transfer.fileSize == largeSize, "offer sparse source length");
    SOCKET reserve = listener(&transfer.port);
    closesocket(reserve);
    HANDLE worker = CreateThread(NULL, 0, send_thread, &transfer, 0, NULL);
    check(worker != NULL, "start native large send");
    SOCKET peer = connect_sender(transfer.port);
    bound_socket(peer);

    char actual[8192], expected[8192];
    LONGLONG received = 0;
    while (received < largeSize) {
        int count = static_cast<int>(min(static_cast<LONGLONG>(sizeof(actual)), largeSize - received));
        socket_bytes(peer, actual, count, false);
        expected_bytes(received, expected, count);
        if (memcmp(actual, expected, count)) check(false, "large sender payload");
        received += count;
        DWORD ack = htonl(static_cast<DWORD>(received));
        socket_bytes(peer, reinterpret_cast<char*>(&ack), sizeof(ack), true);
    }
    check(WaitForSingleObject(worker, 10000) == WAIT_OBJECT_0, "large sender accepts four-byte rolling ACKs");
    check(InterlockedCompareExchange64(&transfer.bytesTransferred, 0, 0) == largeSize, "large sender progress");
    CloseHandle(worker);
    closesocket(peer);
    check(DeleteFileA("dcc-large-source.bin") != 0, "release sparse source");
    printf("Native sender delivered and peer verified %lld bytes\n", received);
    fflush(stdout);
}

static void large_receive_case() {
    FILETXINFO transfer = {};
    transfer.fileSize = largeSize;
    transfer.hostAddr = INADDR_LOOPBACK;
    transfer.hFile = INVALID_HANDLE_VALUE;
    check(GetFullPathNameA("dcc-large-received.bin", MAX_PATH, transfer.pathName, NULL) > 0, "large destination");
    SOCKET entry = listener(&transfer.port);
    HANDLE worker = CreateThread(NULL, 0, receive_thread, &transfer, 0, NULL);
    check(worker != NULL, "start native large receive");
    SOCKET peer = accept(entry, NULL, NULL);
    check(peer != INVALID_SOCKET, "accept native large receive");
    closesocket(entry);
    bound_socket(peer);

    char expected[8192], actual[8192];
    LONGLONG sent = 0, confirmed = 0;
    while (sent < largeSize) {
        int count = static_cast<int>(min(static_cast<LONGLONG>(sizeof(expected)), largeSize - sent));
        expected_bytes(sent, expected, count);
        socket_bytes(peer, expected, count, true);
        sent += count;
        while (confirmed < sent) {
            DWORD ack = 0;
            socket_bytes(peer, reinterpret_cast<char*>(&ack), sizeof(ack), false);
            // Reconstruct the absolute position independently of the native sender.
            LONGLONG next = (confirmed & ~0xffffffffLL) | ntohl(ack);
            if (next < confirmed) next += 1LL << 32;
            if (next <= confirmed || next > sent) check(false, "receiver cumulative ACK on wire");
            confirmed = next;
        }
    }
    shutdown(peer, SD_SEND);
    check(WaitForSingleObject(worker, 60000) == WAIT_OBJECT_0, "commit complete large receive");
    check(InterlockedCompareExchange64(&transfer.bytesTransferred, 0, 0) == largeSize, "large receiver progress");
    CloseHandle(worker);
    closesocket(peer);
    HANDLE file = CreateFileA(transfer.pathName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER length;
    check(file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &length) && length.QuadPart == largeSize, "committed large file length");
    for (LONGLONG offset = 0; offset < largeSize;) {
        DWORD bytes = 0;
        if (!ReadFile(file, actual, sizeof(actual), &bytes, NULL) || !bytes) check(false, "read large destination");
        expected_bytes(offset, expected, bytes);
        if (memcmp(expected, actual, bytes)) check(false, "large destination payload");
        offset += bytes;
    }
    CloseHandle(file);
    check(DeleteFileA(transfer.pathName) != 0, "release verified receive");
    printf("Native receiver committed and peer verified %lld bytes\n", confirmed);
}

static void progress_dialog_case(const char* client) {
    HMODULE resources = LoadLibraryExA(client, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    check(resources != NULL, "load production dialog resources");
    HINSTANCE previous = AfxGetResourceHandle();
    AfxSetResourceHandle(resources);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_PROGRESS_CLASS};
    check(InitCommonControlsEx(&controls) != FALSE, "register progress control");
    {
        CFileProgress dialog;
        dialog.m_fileTX = new FILETXINFO{};
        dialog.m_fileTX->fileSize = LLONG_MAX;
        dialog.m_bSending = TRUE;
        dialog.m_bytesTotal = "9223372036854775807";
        dialog.m_strFileName = "boundary.dat";
        dialog.m_strOtherGuy = "peer";
        check(dialog.Create(IDD_FILE_TRANSFER) && !dialog.IsWindowVisible(), "create hidden production progress dialog");
        for (LONGLONG count : {largeSize, LLONG_MAX - 1, LLONG_MAX}) {
            InterlockedExchange64(&dialog.m_fileTX->bytesTransferred, count);
            dialog.SendMessage(WM_USER + 1, 3, 0);  // WM_STATCHANGE, WP_BYTESSENT
            CString text, expected;
            expected.Format("%lld", count);
            dialog.GetDlgItemText(IDC_BYTES_SENT, text);
            check(text == expected, "progress bytes survive native message width");
            int pos = dialog.m_fileProgress.GetPos();
            check(pos == (count == largeSize ? 0 : count == LLONG_MAX ? 100 : 99), "progress reaches 100 at completion");
        }
        {
            CWnd* bytesField = dialog.GetDlgItem(IDC_BYTES_SENT);
            CClientDC dc(bytesField);
            CFont* oldFont = dc.SelectObject(bytesField->GetFont());
            CRect rect;
            bytesField->GetClientRect(&rect);
            check(dc.GetTextExtent(dialog.m_bytesTotal).cx <= rect.Width(), "full 19-digit count fits dialog");
            dc.SelectObject(oldFont);
        }
        dialog.DestroyWindow();
    }
    AfxSetResourceHandle(previous);
    FreeLibrary(resources);
}

int main(int argc, char** argv) {
    WSADATA wsa;
    check(WSAStartup(MAKEWORD(2,2), &wsa) == 0, "Winsock");
    check(AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE) != 0, "MFC");
    receive_case(4, "DATA", "DATA", true);
    receive_case(-1, "DATA", "DATA", true);
    receive_case(8, "DATA", "old", true);
    receive_case(4, "DATA", "old", false);
    receive_case(largeSize, "DATA", "old", true);
    send_case();
    boundary_cases();
    bool large = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--large")) large = true;
        else if (!strcmp(argv[i], "--client") && i + 1 < argc) progress_dialog_case(argv[++i]);
        else check(false, "recognized fixture option");
    }
    if (large) {
        large_send_case();
        large_receive_case();
    }
    printf("Classic DCC loopback passed %d checks\n", checks);
    WSACleanup();
    return 0;
}

