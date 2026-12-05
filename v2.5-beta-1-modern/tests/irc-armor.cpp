#include "stdafx.h"
#include "classic_irc_transport.h"
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
#include "chat.h"
#include "../portable-client/ircv3.h"
#endif
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

#ifdef COMIC_CHAT_FULL_CLIENT_TEST
void SetMyName(const char* name);
void SetMyRealName(const char* name);
// The real masked credential dialog is created by CIrcSocket after ArmorTLS verifies the peer.
struct DialogProbe {
    bool token = false, cancel = false, passed = false, seen = false, secondFactor = false;
    const char* secret = nullptr;

    static BOOL CALLBACK inspect(HWND window, LPARAM data) {
        auto& test = *reinterpret_cast<DialogProbe*>(data);
        HWND entry = GetDlgItem(window, IDC_PASSWORD);
        if (!entry || !IsWindowVisible(window)) return TRUE;
        auto textIs = [](HWND control, const char* expected) {
            char actual[128]{};
            return control && GetWindowTextA(control, actual, sizeof(actual)) >= 0 && !strcmp(actual, expected);
        };
        test.seen = true;
        const char* title = test.secondFactor ? "Two-factor sign-in" : test.token ? "Onyx session token" : "IRC account password";
        const char* label = test.secondFactor ? "&Code:" : test.token ? "&Token:" : "&Password:";
        test.passed = textIs(window, title) && textIs(GetDlgItem(window, IDC_CREDENTIAL_LABEL), label) &&
            textIs(GetDlgItem(window, IDC_USERNAME), "stageacct") &&
            textIs(GetDlgItem(window, IDC_SERVERNAME), "localhost") &&
            (GetWindowLongPtr(entry, GWL_STYLE) & ES_PASSWORD) &&
            SendMessage(entry, EM_GETPASSWORDCHAR, 0, 0) != 0 && GetWindowTextLength(entry) == 0 &&
            !IsWindowVisible(GetDlgItem(window, IDC_REMEMBER_PASSWORD)) &&
            SetWindowTextA(entry, test.secret);
        PostMessage(window, WM_COMMAND, test.passed && !test.cancel ? IDOK : IDCANCEL, 0);
        return FALSE;
    }
};

static DialogProbe dialog;

static void CALLBACK inspectDialog(HWND, UINT, UINT_PTR timer, DWORD) {
    EnumThreadWindows(GetCurrentThreadId(), DialogProbe::inspect, reinterpret_cast<LPARAM>(&dialog));
    if (dialog.seen) KillTimer(nullptr, timer);
}

using SocketUnderTest = CIrcSocket;
#else
using SocketUnderTest = CClassicIrcTransport;
static CWinApp application;
#endif

class TestSocket final : public SocketUnderTest {
public:
    std::vector<uint8_t> root;
    std::string transcript;
    std::string accountMode;
    bool accountBound = false, sawPeerNotice = false, sawOwnerChange = false;
    std::string mechanism;  // the SASL mechanism that signed in
    bool ready = false;
    bool unverified = false, verified = false;
    std::string serverFingerprint, clientFingerprint;
    int error = 0;
    bool queued = false;
    bool backpressure = false, roomPolicy = false, revokePending = false, holdWrites = false;
    int blocked = 0;
    unsigned writesAfterReady = 0;
    int Send(const void* bytes, int size, int flags) override {
        if (ready) ++writesAfterReady;
        if (holdWrites) { WSASetLastError(WSAEWOULDBLOCK); return SOCKET_ERROR; }
        const int result = CAsyncSocket::Send(bytes, size, flags);
        if (result == SOCKET_ERROR && GetLastError() == WSAEWOULDBLOCK) ++blocked;
        return result;
    }
    void OnClose(int value) override { error = value ? value : WSAECONNRESET; }
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
    void ProcessMessage(char* line) override {
        if (accountMode == "live-fail-owner-switch" &&
            !strcmp(line, ":localhost NOTICE MFCProbe :You are now identified as stageother\r\n"))
            sawOwnerChange = true;
        std::string locked;
        if (FilterRoomTraffic(line,locked)) return;
        if (!accountMode.empty()) {
            // Only non-sensitive registration events are exposed to this application-level callback.
            if (strstr(line, "AUTHENTICATE") || strstr(line, "SESSIONTOKEN") || strstr(line, "fixture-secret")) {
                error = WSAEINVAL; return;
            }
            if (strstr(line, " 001 ")) {
                accountBound = AuthenticatedAccount() && !strcmp(AuthenticatedAccount(), "stageacct");
                mechanism = m_capabilities->mechanism();
                if (!accountBound) error = WSAEINVAL;
                if (accountMode == "live-fail-owner-switch") {
                    for (const char* change : {"iDeNtIfY stageother example", "@label=test REGISTER stageother * example",
                            "AUTHENTICATE PLAIN", "AUTH ANONYMOUS", "WEBAUTHN auth-finish example",
                            "RECOVERYCODES login stageother example", "NS IDENTIFY stageother example",
                            "PRIVMSG NickServ@localhost :ID example", "LOGOUT"}) {
                        if (QueueLine((std::string(change) + "\r\n").c_str())) { error = WSAEINVAL; return; }
                    }
                    // Signal the ordinary peer to send the same notice text before the real transition.
                    if (!CClassicIrcTransport::QueueLine("NOTICE Provisioner :account origin fixture ready\r\n"))
                        error = WSAEINVAL;
                    return;
                }
                if (accountMode.starts_with("live-")) QueueLine("PING :native-account-check\r\n");
            }
            if (accountMode == "live-fail-owner-switch" && !strncmp(line, ":Provisioner!", 13) &&
                strstr(line, " NOTICE MFCProbe :You are now identified as stageother\r\n")) {
                sawPeerNotice = AuthenticatedAccount() && !strcmp(AuthenticatedAccount(), "stageacct");
                // Independently exercise the inbound check using the daemon's real transition reply.
                if (!sawPeerNotice || !CClassicIrcTransport::QueueLine("IDENTIFY stageother other-fixture-password\r\n"))
                    error = WSAEINVAL;
                return;
            }
            if (accountMode == "sasl-policy-refresh" && !strcmp(line, "PING :policy-check\r\n"))
                QueueLine(MaySendTo("#test") ? "PONG :allowed\r\n" : "PONG :locked\r\n");
            if (!strcmp(line, "PING :timeout\r\n")) {
                m_accountDeadline = GetTickCount64();
                AccountTimeout();
            }
            if (accountMode.starts_with("live-") && strstr(line, "PONG") && strstr(line, "native-account-check"))
                transcript = "PING :two\r\n";
            if (!strcmp(line, "PING :two\r\n")) transcript = line;
            return;
        }
        transcript+=line;
        if (revokePending && strcmp(line,"PING :hold\r\n")==0) {
            holdWrites=true;
            queued=QueueLine("PRIVMSG #one :pending secret\r\n")!=FALSE;
            return;
        }
        if (!roomPolicy || strncmp(line,"PING :check",11)) return;
        QueueLine("PRIVMSG #one :first draft\r\n");
        QueueLine("PRIVMSG #two :second draft\r\n");
        QueueLine("DATA #one CCUDI1 :# Appears as bolo\r\n");
        QueueLine("NOTICE #one,#two :multicast\r\n");
        QueueLine("PONG :checked\r\n");
    }
#else
    void ReceivePlain(const unsigned char* bytes, size_t length) override {
        transcript.append(reinterpret_cast<const char*>(bytes), length);
    }
    void OnConnect(int value) override {
        if (value) error = value;
        else BeginTransport();
    }
#endif
    void OnTransportReady() override {
        ready = true;
        unverified = UnverifiedTls() && !VerifiedTls();
        verified = VerifiedTls();
        serverFingerprint = ServerFingerprint();
        clientFingerprint = ClientFingerprint();
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
        if (!accountMode.empty()) {
            CIrcSocket::OnTransportReady();
            if (QueueLine("PRIVMSG #room :too early\r\n") || AuthenticatedAccount()) {error = WSAEINVAL; return;}
            return;
        }
        if (roomPolicy) {queued=QueueLine("CAP LS 302\r\n")!=FALSE;return;}
        char user[] = "test-user", password[] = "fixture-only";
        queued = SUCCEEDED(HrIrcSetOper(user, password));
#else
        queued = QueueLine("OPER test-user fixture-only\r\n") != FALSE;
#endif
        if (backpressure) {
            for (int i = 0; i < 110 && queued; ++i) {
                const std::string line = "PRIVMSG #test :" + std::to_string(i) + " " + std::string(450, 'q') + "\r\n";
                queued = QueueLine(line.c_str()) != FALSE;
            }
        }
    }
    const char* CreateTlsClient(cc_armor_client** client, LPCSTR host) override {
        if (root.empty()) return CClassicIrcTransport::CreateTlsClient(client, host);
        const cc_armor_bytes ca{root.data(), root.size()};
        return cc_armor_create(client, {reinterpret_cast<const uint8_t*>(host), strlen(host)}, &ca, 1,
                               std::time(nullptr), 0);
    }
};

int main(int argc, char** argv) {
    if (argc != 5 && argc != 6) return 1;
    const bool interactive = strstr(argv[4], "-dialog-") != nullptr;
    if (interactive) {
        if (argc != 6) return 17;
        // Create the test windows on a fresh desktop. Never switch the input desktop.
        const std::string name = "ComicChatCredential" + std::to_string(GetCurrentProcessId());
        HDESK desk = CreateDesktopA(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desk || !SetThreadDesktop(desk)) return 17;
    }
    if (!AfxWinInit(GetModuleHandle(nullptr), nullptr, GetCommandLineA(), SW_HIDE) || !AfxSocketInit()) return 1;
    TestSocket client;
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
    if (FAILED(client.HrInitAlloc(2048))) return 10;
    char nick[]="guest", name[96], real[]="guest";
    memset(name,'a',sizeof(name)-1); name[sizeof(name)-1]=0;
    if (client.HrIrcLogin(FALSE,nick,name,real,nullptr,FALSE)!=E_INVALIDARG) return 13;
    char invalidReal[]="line\r\nbreak";
    if (client.HrIrcLogin(FALSE,nick,nick,invalidReal,nullptr,FALSE)!=E_INVALIDARG) return 14;
#endif
    if (strcmp(argv[2], "system") != 0) {
        FILE* file = nullptr;
        if (fopen_s(&file, argv[2], "rb") != 0) return 2;
        unsigned char der[4096];
        const auto size = fread(der, 1, sizeof(der), file);
        fclose(file);
        if (!size || size == sizeof(der)) return 2;
        client.root.assign(der, der + size);
    }
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
    CWnd timerWindow;
    if (!strncmp(argv[4], "sasl-", 5) || !strncmp(argv[4], "live-", 5)) {
        if (!timerWindow.CreateEx(0, AfxRegisterWndClass(0), "Fixture timers", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr)) return 15;
        AfxGetThread()->m_pMainWnd = &timerWindow;
        SetMyName("MFCProbe");
        SetMyRealName("Comic Chat");
        client.accountMode = argv[4];
        const bool token = client.accountMode.ends_with("-token");
        const bool secondFactor = client.accountMode == "live-dialog-2fa";
        const bool external = client.accountMode == "sasl-external";
        const char* secret = getenv("NATIVE_SASL_TEST_SECRET");
        std::string sample = "fixture-secret";
        if (client.accountMode == "sasl-framing") sample.assign(289, 'x'); // 300 PLAIN bytes -> exactly 400 Base64.
        if (client.accountMode == "sasl-long") sample.assign(610, 'y');
        if (interactive) {
            // Load the packaged dialog template/strings directly from this architecture's CChat.exe.
            HMODULE resources = LoadLibraryExA(argv[5], nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
            if (!resources || !FindResource(resources, MAKEINTRESOURCE(IDD_PASSWORD), RT_DIALOG)) return 17;
            AfxSetResourceHandle(resources);
            theApp.m_strConnectedServer = "localhost";
            dialog.token = token;
            dialog.secondFactor = secondFactor;
            dialog.cancel = client.accountMode.find("cancel") != std::string::npos;
            dialog.secret = secondFactor ? getenv("NATIVE_SASL_TEST_CODE") : secret ? secret : "fixture-secret";
            if (!dialog.secret) return 18;
            if (!SetTimer(nullptr, 0, 50, inspectDialog)) return 17;
        }
        if (external) client.SetAuthentication(6, nullptr, nullptr);
        else client.SetAuthentication(token ? 5 : 4, "stageacct",
                                      interactive && !secondFactor ? nullptr : (secret ? secret : sample.c_str()));
    }
#endif
    if (!client.Create()) return 3;
    client.backpressure = strcmp(argv[4], "backpressure") == 0;
    client.revokePending = strcmp(argv[4],"revokepending")==0;
    client.roomPolicy = client.revokePending || strcmp(argv[4], "policy") == 0;
    if (client.backpressure) {
        int bytes = 1024;
        if (!client.SetSockOpt(SO_SNDBUF, &bytes, sizeof(bytes))) return 9;
    }
    client.ConfigureTransport(argv[3], TRUE);
    // A PEM client identity; "insecure" also accepts an untrusted, misnamed server.
    const bool insecure = strcmp(argv[4], "insecure") == 0;
    // "pinned" trusts the untrusted, misnamed server by its fingerprint; "pinned-wrong" must refuse it.
    const bool pinned = strcmp(argv[4], "pinned") == 0;
    if (pinned || strcmp(argv[4], "pinned-wrong") == 0) {
        const char* pin = getenv("IRC_ARMOR_PIN");
        if (!pin) return 18;
        client.ConfigureTlsIdentity(nullptr, FALSE, pin);
    }
    if (insecure || strcmp(argv[4], "sasl-external") == 0) {
        const char* identity = getenv("IRC_ARMOR_CLIENT_IDENTITY");
        if (!identity) return 18;
        client.ConfigureTlsIdentity(identity, insecure);
    }
    if (client.QueueLine("PASS early-secret\r\n")) return 4;
    if (client.Connect("127.0.0.1", atoi(argv[1]))) client.OnConnect(0);
    else if (WSAGetLastError() != WSAEWOULDBLOCK) return 5;
    const ULONGLONG end = GetTickCount64() + 15000;
    while (GetTickCount64() < end && !client.error && client.transcript.find("PING :two\r\n") == std::string::npos) {
        MSG message;
        while (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE)) {
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
            // The main frame routes this timer in the application.
            if (message.message == WM_TIMER && message.wParam == ID_SECOND_FACTOR) {
                timerWindow.KillTimer(ID_SECOND_FACTOR);
                client.PromptSecondFactor();
                continue;
            }
#endif
            TranslateMessage(&message);
            DispatchMessage(&message);
        }
        client.DispatchWriteError();
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    }
    if (!client.accountMode.empty()) {
#ifdef COMIC_CHAT_FULL_CLIENT_TEST
        const bool reject = client.accountMode.find("fail-") != std::string::npos;
        // Live password sign-in must use SCRAM: the daemon holds a verifier
        // for the account registered moments earlier.
        const bool password = client.accountMode == "live-plain" || client.accountMode == "live-dialog-plain" ||
                              client.accountMode == "live-dialog-2fa";
        const bool ok = reject ? client.error == WSAEACCES && !client.AuthenticatedAccount() &&
            (client.accountMode != "live-fail-owner-switch" || (client.sawPeerNotice && client.sawOwnerChange && client.accountBound)) :
            !client.error && client.accountBound && !client.transcript.empty() &&
            (!password || client.mechanism == "SCRAM-SHA-512");
        if (!ok) fprintf(stderr, "Account probe error=%d TLS=%d account=%d finished=%d mechanism=%s\n", client.error, int(client.ready),
                         int(client.accountBound), int(!client.transcript.empty()), client.mechanism.c_str());
        client.Close();
        AfxGetThread()->m_pMainWnd = nullptr;
        if (interactive && !(dialog.seen && dialog.passed && (!dialog.cancel || !client.writesAfterReady))) {
            fprintf(stderr, "The credential dialog or its controls did not match the native resource (seen=%d passed=%d).\n", int(dialog.seen), int(dialog.passed));
            return 17;
        }
        return ok ? 0 : 16;
#endif
    }
    client.Close();
    if (client.revokePending) return client.holdWrites && client.queued && client.error==WSAEACCES ? 0 : 12;
    if (client.roomPolicy)
        return client.ready && client.queued && client.transcript.find("[Encrypted room message]")!=std::string::npos &&
            client.transcript.find("secret-cipher")==std::string::npos ? 0 : 11;
    if (pinned)
        return client.ready && client.queued && client.verified && !client.unverified &&
               client.transcript == "PING :one\r\nPING :two\r\n" ? 0 : 8;
    if (strcmp(argv[4], "pinned-wrong") == 0)
        return client.error && !client.ready && client.transcript.empty() && !client.PinMismatch().IsEmpty() ? 0 : 7;
    if (insecure) {
        printf("server=%s client=%s\n", client.serverFingerprint.c_str(), client.clientFingerprint.c_str());
        return client.ready && client.queued && client.unverified && client.transcript == "PING :one\r\nPING :two\r\n" ? 0 : 8;
    }
    if (strcmp(argv[4], "accept") == 0 || client.backpressure)
        return client.ready && client.queued && (!client.backpressure || client.blocked) &&
               client.transcript == "PING :one\r\nPING :two\r\n" ? 0 : 6;
    return client.error && !client.ready && !client.queued && client.transcript.empty() ? 0 : 7;
}
