#include "stdafx.h"
#include "chatprot.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "defines.h"
#include "utils.h"
#include "chatsrv.h"

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "IRC send queue: %s (Winsock %d)\n", message, WSAGetLastError());
        std::exit(1);
    }
}

class ScriptedSocket final : public CIrcSocket {
public:
    std::vector<int> writes;
    size_t step = 0;
    std::string received;
    int closeError = 0;

    int Send(const void* bytes, int size, int) override {
        const int next = step < writes.size() ? writes[step++] : size;
        if (next < 0) {
            WSASetLastError(-next);
            return SOCKET_ERROR;
        }
        const int count = min(next, size);
        received.append(static_cast<const char*>(bytes), count);
        return count;
    }
    void OnClose(int error) override {
        check(!closeError, "write error delivered twice");
        closeError = error;
    }
    void connectForTest() {
        check(Create(0, SOCK_STREAM, 0), "create scripted socket");
    }
};

class TestProfile final : public CChatServer {
public:
    using CChatServer::CChatServer;
    using CChatServer::WriteToData;
};

void transportSettings() {
    unsigned char legacy[]{1, 0x43, 0x1a};  // Historical port record for 6723.
    TestProfile profile("example.test", legacy, sizeof(legacy));
    check(!profile.m_bUseTls && profile.m_nPort == 6723, "legacy profile preserves plaintext and custom port");
    profile.m_bUseTls = TRUE;
    profile.m_bOnyx = TRUE;
    PVOID bytes = nullptr;
    UINT length = 0;
    check(profile.WriteToData(&bytes, &length), "write secure server profile");
    TestProfile restored("example.test", bytes, length);
    free(bytes);
    check(restored.m_bUseTls && restored.m_bOnyx && restored.m_nPort == 6723, "restore secure custom-port profile");
    unsigned char remembered[]{6, 1, 7};
    TestProfile withPassword("example.test", remembered, sizeof(remembered));
    check(withPassword.m_bRememberPassword && withPassword.m_bUseTls, "stored login preserves following TLS marker");
    for (unsigned char type : {4, 5}) {
        unsigned char data[]{2, type, 3, 0, 's', 'a', 'm', 0};
        TestProfile account("example.test", data, sizeof(data));
        check(account.m_bUseTls && account.m_nAuthenticationType == type, "SASL always requires TLS");
        account.m_pszPassword = strdup("private-fixture");
        account.m_bRememberPassword = TRUE;
        check(account.WriteToData(&bytes, &length), "write SASL profile");
        TestProfile loaded("example.test", bytes, length);
        free(bytes);
        check(loaded.m_bUseTls && loaded.m_nAuthenticationType == type && !strcmp(loaded.m_pszUserName, "sam") &&
              !loaded.m_pszPassword && !loaded.m_bRememberPassword, "SASL persists only account and mechanism");
        ScriptedSocket unverified;
        unverified.SetAuthentication(type, "sam", "private-fixture");
        unverified.connectForTest();
        unverified.ConfigureTransport("example.test", FALSE);
        unverified.OnConnect(0);
        unverified.DispatchWriteError();
        check(unverified.closeError && unverified.received.empty() && !unverified.AuthenticatedAccount(),
              "SASL cannot send registration or credentials over plaintext");
    }
    TestProfile identity("example.test");
    identity.m_pszClientCert = strdup("C:/certs/me.pem");
    identity.m_bAllowUnverified = TRUE;
    check(identity.WriteToData(&bytes, &length), "write client certificate profile");
    TestProfile withIdentity("example.test", bytes, length);
    free(bytes);
    check(withIdentity.m_bUseTls && withIdentity.m_pszClientCert && !strcmp(withIdentity.m_pszClientCert, "C:/certs/me.pem") &&
          withIdentity.m_bAllowUnverified && withIdentity.AllowsUnverifiedTls(),
          "client certificate and unverified TLS persist and imply TLS");
    withIdentity.m_bOnyx = TRUE;
    check(!withIdentity.AllowsUnverifiedTls(), "Onyx never runs over unverified TLS");
    withIdentity.m_bOnyx = FALSE;
    for (unsigned char type : {4, 5, 6}) {
        withIdentity.m_nAuthenticationType = type;
        check(!withIdentity.AllowsUnverifiedTls(), "SASL never runs over unverified TLS");
    }
    TestProfile pinned("example.test");
    const std::string pin(64, 'a');
    pinned.m_pszPinnedCert = strdup(pin.c_str());
    pinned.m_bAllowUnverified = TRUE;
    check(pinned.WriteToData(&bytes, &length), "write pinned certificate profile");
    TestProfile withPin("example.test", bytes, length);
    free(bytes);
    check(withPin.m_bUseTls && withPin.m_pszPinnedCert && pin == withPin.m_pszPinnedCert && !withPin.AllowsUnverifiedTls(),
          "a pinned certificate persists and replaces unverified TLS");
    uint8_t digest[32];
    check(CClassicIrcTransport::ParseFingerprint("AB:cd ef-01" "23456789abcdef0123456789abcdef0123456789abcdef0123456789", digest) &&
          digest[0] == 0xab && digest[1] == 0xcd && digest[2] == 0xef && digest[31] == 0x89,
          "fingerprints accept separators and either case");
    check(!CClassicIrcTransport::ParseFingerprint("abcd", digest) &&
          !CClassicIrcTransport::ParseFingerprint(std::string(65, 'a').c_str(), digest) &&
          !CClassicIrcTransport::ParseFingerprint(std::string(64, 'g').c_str(), digest),
          "fingerprints must be exactly 64 hex digits");
    unsigned char external[]{2, 6};
    TestProfile certificateLogin("example.test", external, sizeof(external));
    check(certificateLogin.m_bUseTls && CChatServer::UsesSasl(certificateLogin.m_nAuthenticationType),
          "SASL EXTERNAL requires TLS");
    unsigned char truncated[]{1};
    TestProfile damaged("example.test", truncated, sizeof(truncated));
    check(damaged.m_bUseTls, "truncated profile cannot enable plaintext login");
    if (!CClassicIrcTransport::ArmorAvailable()) {
        ScriptedSocket socket;
        socket.connectForTest();
        socket.ConfigureTransport("example.test", TRUE);
        check(!socket.QueueLine("PASS fixture-only\r\n"), "secure profile rejects early credential");
        socket.OnConnect(0);
        socket.DispatchWriteError();
        check(socket.closeError && socket.received.empty(), "unavailable TLS closes without sending any IRC");
    }
}

void scriptedWrites() {
    ScriptedSocket socket;
    socket.connectForTest();
    const std::string first(50000, 'A'), second(24000, 'B');
    socket.writes = {40000, -WSAEWOULDBLOCK};
    check(socket.QueueLine(first.c_str()), "short write and would-block");
    check(socket.received.size() == 40000, "partial progress");
    check(socket.QueueLine(second.c_str()), "append across end of ring");
    check(socket.received.size() == 40000, "wait for FD_WRITE");
    socket.OnSend(0);
    check(socket.received == first + second, "send order and wraparound");

    socket.step = 0;
    socket.writes = {-WSAEWOULDBLOCK};
    const std::string full(64 * 1024, 'X');
    check(socket.QueueLine(full.c_str()), "exact queue capacity");
    check(!socket.QueueLine("overflow"), "reject unbufferable line");
    check(socket.m_hSocket == INVALID_SOCKET && !socket.closeError, "close wire before query teardown");
    socket.DispatchWriteError();
    socket.DispatchWriteError();
    check(socket.closeError == WSAENOBUFS, "overflow reason");

    socket.Reset();
    socket.closeError = 0;
    socket.connectForTest();
    socket.step = 0;
    socket.writes = {-WSAEWOULDBLOCK};
    char account[] = "test-account", example[] = "test-only-value";
    check(SUCCEEDED(socket.HrIrcSetOper(account, example)), "queue operator authentication");
    socket.Close();
    socket.connectForTest();
    socket.OnSend(0);
    check(socket.QueueLine("new"), "new session writable");
    check(socket.received == first + second + "new", "discard prior connection bytes");

    socket.step = 0;
    socket.writes = {1, -WSAECONNRESET};
    check(!socket.QueueLine("xy"), "fatal send error");
    socket.DispatchWriteError();
    check(socket.closeError == WSAECONNRESET, "fatal reason");

    socket.closeError = 0;
    socket.Reset();
    socket.connectForTest();
    socket.OnSend(WSAENETDOWN);
    socket.Reset();
    socket.DispatchWriteError();
    check(!socket.closeError, "explicit reset cancels stale write failure");
}

class NetworkSocket final : public CIrcSocket {
public:
    int blocks = 0;
    int writableEvents = 0;
    int Send(const void* bytes, int size, int flags) override {
        const int result = CAsyncSocket::Send(bytes, size, flags);
        if (result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) ++blocks;
        return result;
    }
    void OnSend(int error) override {
        ++writableEvents;
        CIrcSocket::OnSend(error);
    }
};

void nativeWrites() {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
    check(listener != INVALID_SOCKET, "create listener");
    int bufferBytes = 4096;
    check(setsockopt(listener, SOL_SOCKET, SO_RCVBUF, (char*)&bufferBytes, sizeof(bufferBytes)) == 0, "listen receive buffer");
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(listener, (sockaddr*)&address, sizeof(address)) == 0 && listen(listener, 1) == 0, "listen");
    int length = sizeof(address);
    check(getsockname(listener, (sockaddr*)&address, &length) == 0, "listen address");
    SOCKET connection = socket(AF_INET, SOCK_STREAM, 0);
    check(connect(connection, (sockaddr*)&address, sizeof(address)) == 0, "loopback connect");
    SOCKET peer = accept(listener, NULL, NULL);
    check(peer != INVALID_SOCKET, "accept peer");
    closesocket(listener);
    check(setsockopt(connection, SOL_SOCKET, SO_SNDBUF, (char*)&bufferBytes, sizeof(bufferBytes)) == 0, "send buffer");
    u_long nonblocking = 1;
    check(ioctlsocket(peer, FIONBIO, &nonblocking) == 0, "nonblocking peer");
    NetworkSocket client;
    check(client.Attach(connection, FD_WRITE | FD_CLOSE), "attach native socket");

    std::string expected;
    std::string line = "PRIVMSG #test :" + std::string(470, 'x') + "\r\n";
    while (!client.blocks && expected.size() < 32 * 1024 * 1024) {
        check(client.QueueLine(line.c_str()), "queue data for paused peer");
        expected += line;
    }
    check(client.blocks != 0, "kernel reported WSAEWOULDBLOCK");
    const char marker[] = "PONG :after-backpressure\r\n";
    check(client.QueueLine(marker), "queue marker behind blocked write");
    expected += marker;

    std::string received;
    char buffer[8192];
    const ULONGLONG start = GetTickCount64();
    while (received.size() < expected.size() && GetTickCount64() - start < 15000) {
        int bytes = recv(peer, buffer, sizeof(buffer), 0);
        if (bytes > 0) received.append(buffer, bytes);
        else check(bytes == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK, "read peer");
        MSG msg;
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (bytes == SOCKET_ERROR) MsgWaitForMultipleObjects(0, NULL, FALSE, 2, QS_ALLINPUT);
    }
    check(client.writableEvents > 0 && received == expected, "FD_WRITE drained all queued bytes in order");
    client.Close();
    closesocket(peer);
}

} // namespace

int main() {
    check(AfxWinInit(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_HIDE), "initialize MFC");
    check(AfxSocketInit(), "initialize Winsock");
    transportSettings();
    scriptedWrites();
    nativeWrites();
    std::puts("Classic IRC send queue passed scripted and native FD_WRITE loopback tests");
}
