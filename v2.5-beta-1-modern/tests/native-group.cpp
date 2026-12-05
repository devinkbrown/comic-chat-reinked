// A test-only command pipe drives an original MFC socket/window on a private desktop.
#include "stdafx.h"
#include "chat.h"
#include "../onyx_native/group_wire.h"
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
#include "../onyx_native/private_pose.h"
#include "native-private-output.h"
#include "native-pose-reference.h"
#endif
#include "../onyx_native/review_bridge.h"
#include <array>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>
#ifdef COMIC_CHAT_NATIVE_BALLOON_TEST
#include "../onyx_native/private_balloon.h"
bool checkPrivateBalloon(CWnd&,std::string_view);
#ifdef COMIC_CHAT_NATIVE_PAIR_TEST
bool checkPrivatePair(CWnd&);
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
#include "../onyx_native/private_pair_panel.h"
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
#include "pair-snapshot.h"
#include <functional>
bool routeBoundPair(const PairSnapshot&,const std::function<bool()>&,const std::function<bool()>&);
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
extern long pairViewRetainedHandles;
#endif
#endif
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
#include "../onyx_native/private_continuation.h"
#endif
#endif
void SetMyName(const char *);
void SetMyRealName(const char *);
extern "C" __declspec(dllimport) int group_ui(const char *, const char *, const char *, const char *, char *,
                                              unsigned);
static void reply(const std::string &s) {
    puts(s.c_str());
    fflush(stdout);
}
class Socket : public CIrcSocket {
  public:
    std::vector<unsigned char> ca;
    bool registered = false, failed = false;
    int redacted = 0;
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
    std::string tagNext;
    bool taggedReceived = false;
#endif
    int fence = 0;
    bool armHold = false, blockWrites = false, sawBlocked = false, revoked = false;
    // Room-call signaling observed on this socket. Holding the media key keeps the
    // dialog before its device boundary, so the fixture never opens a real device.
    bool holdMediaKey = false;
    int mediaAcks = 0, mediaCandidates = 0, mediaKeys = 0;
    int Send(const void *p, int n, int flags) override {
        if (blockWrites) {
            sawBlocked = true;
            WSASetLastError(WSAEWOULDBLOCK);
            return SOCKET_ERROR;
        }
        return CAsyncSocket::Send(p, n, flags);
    }
    bool testingOwnerLoss = false;
    void inject(std::string wire) {
        std::string locked;
        auto *input = wire.data();
        FilterRoomTraffic(input, locked);
    }
    bool canDrawPrivatePage() {
        return GroupOperation(TransportGeneration(), group_state, "#MfC", nullptr, 0) ==
               (group_authenticated | group_capable | group_required);
    }
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
    bool pairSnapshot(std::string_view revision,PairSnapshot& out) {
        return canDrawPrivatePage() && cc_review_test_pair(m_nativeReview,this,TransportGeneration(),
            "#MfC",4,revision.data(),revision.size(),&out);
    }
    bool rejectsOtherWorkspace(CWnd& parent,std::string_view revision) {
        PairSnapshot out{};
        if (!pairSnapshot(revision,out)) return false;
        SecureZeroMemory(&out,sizeof(out));
        char otherOwner{};
        const auto generation=TransportGeneration();
        auto* other=cc_review_create(parent.GetSafeHwnd(),&otherOwner,generation,"localhost",1,"fixture",
            "other",[](void*,uint32_t,const char*,size_t){return 0;});
        if (!other) return false;
        struct Reset { cc_native_review* target; ~Reset(){if(target)cc_review_reset(target);} } reset{other};
        if (!cc_review_group_attach(other,[](void*,uint32_t,cc_group_operation,const char*,const char*,size_t){return 0;},
                                    "Other","")) return false;
        cc_review_group_present(other,"#Else");
        auto accepts=[&](cc_native_review* handle,void* owner,uint32_t gen,std::string_view target,std::string_view ticket) {
            return cc_review_test_pair(handle,owner,gen,target.data(),target.size(),ticket.data(),ticket.size(),&out);
        };
        unsigned failures=0;
        failures+=accepts(other,this,generation,"#MfC",revision);
        failures+=accepts(m_nativeReview,&otherOwner,generation,"#MfC",revision);
        failures+=accepts(m_nativeReview,this,generation+1,"#MfC",revision);
        failures+=accepts(m_nativeReview,this,generation,"#Else",revision);
        failures+=accepts(other,&otherOwner,generation,"#Else",revision);
        failures+=accepts(other,&otherOwner,generation,"#Else","");
        cc_review_reset(other);reset.target=nullptr;
        failures+=accepts(other,&otherOwner,generation,"#Else","");
        const bool valid=!failures && pairSnapshot(revision,out);
        SecureZeroMemory(&out,sizeof(out));
        return valid;
    }
#endif
    bool securityTransition(const std::string &kind) {
        const auto capable = [&] {
            return (GroupOperation(TransportGeneration(), group_state, "#MfC", nullptr, 0) & group_capable) !=
                   0;
        };
        if (!AuthenticatedAccount() || !capable())
            return false;
        const auto server = ":" + m_accountServer + " ";
        const auto nick = m_accountNick;
        inject("@label=peer :other!u@h CAP " + nick + " DEL :onyx/e2ee");
        inject("@batch=peer :other!u@h 901 " + nick + " :logged out");
        if (!AuthenticatedAccount() || !capable())
            return false;
        if (kind == "CAP") {
            inject("@label=server-change " + server + "CAP " + nick + " DEL :onyx/e2ee");
            if (capable())
                return false;
            inject("@label=old " + server + "CAP " + nick + " ACK :onyx/e2ee");
            return !capable();
        }
        testingOwnerLoss = true;
        if (kind == "LOGOUT")
            inject("@batch=server-change " + server + "901 " + nick + " :logged out");
        else if (kind == "ACCOUNT")
            inject("@label=server-change :" + nick + "!u@h ACCOUNT *");
        else if (kind == "OWNER")
            inject("@batch=server-change " + server + "900 " + nick + " " + nick + "!u@h other :logged in");
        else if (kind == "NICK")
            inject("@label=server-change :" + nick + "!u@h NICK :renamed");
        else
            return false;
        return !AuthenticatedAccount() && !CanReviewDevices() && !MaySendTo("#MfC");
    }
    bool redactionProbe() {
        for (const char *verb : {"pRiVmSg", "NOTICE", "DATA", "WHISPER", "EDIT"}) {
            std::string raw =
                std::string("@account=someone :user!i@h ") + verb + " @#MfC :MFC confidential forbidden";
            auto *bytes = raw.data();
            std::string safe;
            const bool consumed = FilterRoomTraffic(bytes, safe);
            if (!consumed &&
                (!strstr(bytes, "[Encrypted room message]") || strstr(bytes, "MFC confidential")))
                return false;
        }
        return true;
    }
    const char *CreateTlsClient(cc_armor_client **client, LPCSTR host) override {
        const cc_armor_bytes root{ca.data(), ca.size()};
        return cc_armor_create(client, {reinterpret_cast<const uint8_t *>(host), strlen(host)}, &root, 1,
                               std::time(nullptr), 0);
    }
    void OnClose(int value) override {
        if ((testingOwnerLoss || blockWrites) && value == WSAEACCES)
            revoked = true;
        else
            failed = true;
    }
    void ProcessMessage(char *line) override {
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
        std::string tagged;
        if (!tagNext.empty() && strstr(line, " PRIVMSG ") && strstr(line, " :ONYXROOM1 ")) {
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
            if (tagNext=="wrong-account") {
                tagged=line;
                const auto p=tagged.find("account=mfcowner");
                if (p!=tagged.npos && p<tagged.find(' ')) {
                    tagged.replace(p,16,"account=mfcguest");
                    taggedReceived=true;
                }
                line=tagged.data();
                tagNext.clear();
            } else
#endif
            {
            tagged = "@" + tagNext + "=historical" +
                     (*line == '@' ? std::string(";") + std::string(line + 1) : std::string(" ") + line);
            line = tagged.data();
            taggedReceived = true;
            tagNext.clear();
            }
        }
#endif
        if (armHold && strstr(line, ":E2EEKEY END account=mfcowner ")) {
            armHold = false;
            blockWrites = true;
        }
        if (strstr(line, " MEDIA OFFER-ACK ") || strstr(line, " MEDIA ANSWER-ACK "))
            ++mediaAcks;
        if (strstr(line, " MEDIA NATIVE "))
            ++mediaCandidates;
        if (strstr(line, " MEDIA NATIVE-MACKEY ")) {
            ++mediaKeys;
            if (holdMediaKey)
                return;
        }
        std::string locked;
        if (FilterRoomTraffic(line, locked))
            return;
        if (strstr(line, " PONG ") && strstr(line, "mfc-test-wire-fence"))
            ++fence;
        if (strstr(line, " 001 "))
            registered = CanReviewDevices();
        if (strstr(line, "[Encrypted room message]")) {
            ++redacted;
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
            if (const auto *body = strstr(line, " :")) {
                projectedBody = body + 2;
                projectedBody.erase(projectedBody.find_last_not_of("\r\n") + 1);
            }
#endif
        }
        if (strstr(line, "MFC confidential") || strstr(line, "# Appears as") || strstr(line, "ONYXROOM1 ") ||
            strstr(line, "E2EE.WELCOME"))
            failed = true;
    }
};

static bool deployedRuntime() {
    wchar_t root[32768]{};
    const auto length = GetEnvironmentVariableW(L"COMIC_CHAT_EXPECT_RUNTIME", root, 32768);
    if (!length)
        return true;
    if (length >= 32768)
        return false;
    for (const wchar_t *name :
         {L"classic_onyx_review.dll", L"Qt6Core.dll", L"Qt6Gui.dll", L"Qt6Widgets.dll", L"qwindows.dll"}) {
        wchar_t actual[32768]{};
        const auto handle = GetModuleHandleW(name);
        if (!handle || !GetModuleFileNameW(handle, actual, 32768))
            return false;
        const std::wstring expected =
            std::wstring(root) + (wcscmp(name, L"qwindows.dll") == 0 ? L"\\platforms\\" : L"\\") + name;
        if (CompareStringOrdinal(expected.c_str(), -1, actual, -1, TRUE) != CSTR_EQUAL)
            return false;
    }
    return true;
}

static bool protectedWireBoundaries() {
    const auto admitted = [](const std::string &line) {
        const auto message = ircv3::parse(line);
        return message && classic_onyx::protectedFrame(*message, "#room");
    };
    const std::string prefix = "@+onyx/e2ee=mls PRIVMSG #room :ONYXROOM1 ";
    const std::string envelope = "AQAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    return admitted(prefix + envelope) &&
           !admitted(prefix + "AQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA") &&
           !admitted(prefix + envelope + "=") &&
           !admitted(prefix + envelope.substr(0, envelope.size() - 1) + "B") &&
           !admitted(prefix + std::string(4088, 'A')) &&
           !admitted("@+onyx/e2ee=mls PRIVMSG #other :ONYXROOM1 " + envelope) &&
           !admitted("@+onyx/e2ee=mls;label=extra PRIVMSG #room :ONYXROOM1 " + envelope) &&
           !admitted("PRIVMSG #room :clear") &&
           !admitted("E2EEGROUP #room commit ogc1-aaaaaaaaaaaaaaaaaaaaaa :arbitrary");
}

int main(int argc, char **argv) {
    if (!protectedWireBoundaries())
        return 9;
    if (argc != 4)
        return 1;
    const std::string name = "ComicChatGroup" + std::to_string(GetCurrentProcessId());
    auto desk = CreateDesktopA(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk) ||
        !AfxWinInit(GetModuleHandle(nullptr), nullptr, GetCommandLineA(), SW_HIDE) || !AfxSocketInit())
        return 2;
    CWnd owner;
    Socket c;
    if (!owner.CreateEx(0, AfxRegisterWndClass(0), "MFC protected fixture", WS_POPUP, 0, 0, 60, 60, nullptr,
                        nullptr) ||
        FAILED(c.HrInitAlloc(512)))
        return 3;
    AfxGetThread()->m_pMainWnd = &owner;
#ifdef COMIC_CHAT_NATIVE_LATIN_PAGES
    if (!strcmp(argv[1],"--check-latin-acp")) {
        if (GetACP()!=65001 || !checkPrivateBalloon(owner,"ASCII process check")) return 95;
        AfxGetThread()->m_pMainWnd=nullptr;
        puts("UTF-8 test process retained ASCII paging and rejected the ANSI extension.");
        return 0;
    }
#endif
    FILE *f = nullptr;
    if (fopen_s(&f, argv[2], "rb"))
        return 4;
    std::array<unsigned char, 4096> root{};
    const auto n = fread(root.data(), 1, root.size(), f);
    fclose(f);
    if (!n || n == root.size())
        return 4;
    c.ca.assign(root.begin(), root.begin() + n);
    SetMyName(argv[3]);
    SetMyRealName("Comic Chat");
    const auto secret = "disposable-" + std::string(argv[3]) + "-password";
    c.SetAuthentication(4, argv[3], secret.c_str());
    c.ConfigureRoomPolicies(true);
    c.ConfigureTransport("localhost", TRUE);
    if (!c.Create())
        return 5;
    if (c.Connect("127.0.0.1", atoi(argv[1])))
        c.OnConnect(0);
    else if (WSAGetLastError() != WSAEWOULDBLOCK)
        return 5;
    const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
    std::string pending;
    auto deadline = GetTickCount64() + 180000;
    bool finished = false;
    while (!finished && !c.failed && GetTickCount64() < deadline) {
        MSG m;
        while (PeekMessage(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessage(&m);
        }
        c.DispatchWriteError();
        c.PollDeviceReview();
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr))
            break;
        if (avail) {
            std::array<char, 8192> b{};
            DWORD count = 0;
            if (!ReadFile(pipe, b.data(), min(avail, DWORD(b.size())), &count, nullptr))
                break;
            pending.append(b.data(), count);
            while (auto pos = pending.find('\n') + 1) {
                auto ln = pending.substr(0, pos - 1);
                pending.erase(0, pos);
                if (!ln.empty() && ln.back() == '\r')
                    ln.pop_back();
                auto word = [&] {
                    const auto space = ln.find(' ');
                    if (space == std::string::npos) {
                        std::string last;
                        last.swap(ln);
                        return last;
                    }
                    auto token = ln.substr(0, space);
                    ln.erase(0, space + 1);
                    return token;
                };
                const auto op = word();
                std::string which, id, val;
#ifdef COMIC_CHAT_NATIVE_POSE_ACCEPTANCE
                if (op == "TAGNEXT") {
                    const auto tag = word();
                    c.taggedReceived = false;
                    if (tag != "batch" && tag != "label"
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
                        && tag!="wrong-account"
#endif
                    )
                        reply("NO");
                    else {
                        c.tagNext = tag;
                        reply("OK");
                    }
                    continue;
                }
                if (op == "TAGGED") {
                    reply(c.taggedReceived ? "OK" : "NO");
                    continue;
                }
#ifdef COMIC_CHAT_NATIVE_PAIR_TEST
                if (op == "PAIR") {
                    reply(checkPrivatePair(owner) && preservedOutput(owner,c,argv[3]) ? "OK" : "NO");
                    continue;
                }
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
                if (op=="PAIRSCOPES") {
                    const auto revision=word();
                    reply(revision.size()==32 && ln.empty() && c.rejectsOtherWorkspace(owner,revision) ? "OK" : "NO");
                    continue;
                }
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
                if (op=="PAIRREF") {
                    // Independently render the authenticated pair for the panel comparison.
                    PairSnapshot snap{};
                    struct Wipe { PairSnapshot& s; ~Wipe(){SecureZeroMemory(&s,sizeof(s));} } wipe{snap};
                    const auto token=word();
                    if (token.size()!=32 || !ln.empty() || !c.pairSnapshot(token,snap)) { reply("NO"); continue; }
                    std::vector<std::uint32_t> pixels(size_t(classic_private_pair_panel::width)*classic_private_pair_panel::height);
                    using classic_private_pair_panel::Speech;
                    const auto& a=snap.speech[0]; const auto& b=snap.speech[1];
                    const bool drawn=classic_private_pair_panel::draw(Speech{a.avatar,a.face,a.torso,a.text.data()},
                                                                       Speech{b.avatar,b.face,b.torso,b.text.data()},pixels);
                    unsigned h=2166136261u;
                    for (auto color : pixels) h=(h^(color&0xffffffu))*16777619u;
                    SecureZeroMemory(pixels.data(),pixels.size()*sizeof(pixels[0]));
                    reply(drawn ? std::to_string(h) : "NO");
                    continue;
                }
#endif
                if (op=="PAIRTICKET" || op=="PAIRROUTE" || op=="PAIRREVOKE") {
                    PairSnapshot snap{};
                    struct Wipe { PairSnapshot& s; ~Wipe(){SecureZeroMemory(&s,sizeof(s));} } wipe{snap};
                    const bool read=op!="PAIRTICKET";
                    const auto token=read ? word() : std::string();
                    if (!c.canDrawPrivatePage() || !ln.empty() || (read && token.size()!=32) ||
                        !c.pairSnapshot(token,snap)) { reply("NO"); continue; }
                    if (!read) { reply(snap.ticket.data()); continue; }
                    std::array<unsigned,classic_pose::side*classic_pose::side> sample{};
                    const bool registered=drawRegisteredBolo(0,0,sample);
                    const auto handles=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
                    const auto clipboard=GetClipboardSequenceNumber();
                    auto current=[&]{
                        PairSnapshot fresh{};
                        bool admitted=c.pairSnapshot(token,fresh) && fresh.ticket==snap.ticket;
                        for (size_t i=0;admitted && i<snap.speech.size();++i) {
                            const auto& row=snap.speech[i];
                            const auto& latest=fresh.speech[i];
                            admitted=row.avatar==latest.avatar && row.face==latest.face &&
                                     row.torso==latest.torso && row.text==latest.text;
                        }
                        SecureZeroMemory(&fresh,sizeof(fresh));
                        return admitted;
                    };
                    const bool revoke=op=="PAIRREVOKE";
                    bool withdrawn=false;
                    long publicHandles=0;
                    auto projection=[&]{
                        const auto before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
                        const bool clean=preservedOutput(owner,c,argv[3]);
                        if (revoke && clean) withdrawn=c.securityTransition("CAP");
                        publicHandles=long(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS))-long(before);
                        return clean;
                    };
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
                    pairViewRetainedHandles=0;
#endif
                    const bool rendered=registered && routeBoundPair(snap,current,projection);
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW_ACCEPTANCE
                    const long pairRetained=pairViewRetainedHandles<=1 ? pairViewRetainedHandles : 0;
#else
                    const long pairRetained=0;
#endif
                    const bool expected=revoke ? withdrawn && !rendered && !current() : rendered;
                    const bool ok=expected &&
                                  long(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS))<=long(handles)+publicHandles+pairRetained &&
                                  GetClipboardSequenceNumber()==clipboard;
                    reply(ok ? "OK" : "NO");
                    continue;
                }
#endif
                if (op == "OUTPUT") {
                    reply(preservedOutput(owner, c, argv[3]) ? "OK" : "NO");
                    continue;
                }
                if (op == "ROOMOFF") {
                    reply(c.QueueLine("PROP #MfC encryption-policy :off\r\n") ? "OK" : "NO");
                    continue;
                }
                if (op == "ROOMOPEN") {
                    reply(c.MaySendTo("#MfC") ? "OK" : "NO");
                    continue;
                }
#ifdef COMIC_CHAT_NATIVE_BALLOON_TEST
#ifdef COMIC_CHAT_NATIVE_CONTINUATION_TEST
                if (op == "CONTID") {
                    std::array<char,33> token{};
                    const bool current = c.canDrawPrivatePage() && group_ui("protectedRoom","CONTID",
                        "nativePrivateTranscript","",token.data(),token.size());
                    reply(current ? token.data() : "NO");
                    continue;
                }
                if (op == "CONT" || op == "MATCHPAGE") {
                    std::array<char,classic_private_balloon::maxContinuationBytes+1> body{};
                    std::vector<std::uint32_t> surface(320*180);
                    const auto token = word();
                    const auto index = word();
                    if (token.size() != 32 || index.size() != 1 || index[0] < '0' || index[0] > '7' || !ln.empty()) {
                        reply("NO");
                        continue;
                    }
                    const auto page = unsigned(index[0] - '0');
                    unsigned count = 0;
                    const bool admitted = c.canDrawPrivatePage() &&
                        group_ui("protectedRoom","CONTBODY","nativePrivateTranscript",token.c_str(),body.data(),body.size());
                    const bool drawn = admitted &&
                        classic_private_balloon::drawContinuationPage(body.data(),page,185,classic_private_balloon::width/2,surface,count);
                    bool matches = false;
                    if (drawn && op == "MATCHPAGE") {
                        std::vector<std::uint32_t> actual(surface.size());
                        const bool visible = group_ui("protectedRoom","VIEWBYTES","nativePrivateTranscript","",
                                  reinterpret_cast<char*>(actual.data()),unsigned(actual.size()*sizeof(actual[0])));
                        const bool same = surface==actual;
                        if (!visible || !same)
                            fprintf(stderr,"Private page %u/%u visible=%d raster match=%d\n",page+1,count,visible,same);
                        matches = visible && same && preservedOutput(owner,c,argv[3]);
                        SecureZeroMemory(actual.data(),actual.size()*sizeof(actual[0]));
                    }
                    SecureZeroMemory(body.data(),body.size());
                    SecureZeroMemory(surface.data(),surface.size()*sizeof(surface[0]));
                    reply(op=="MATCHPAGE" ? (matches ? "OK" : "NO") : drawn ? std::to_string(count) : "NO");
                    continue;
                }
#endif
                if (op == "DROPVIEW") {
                    c.Close();
                    reply(group_ui("protectedRoom", "NOVIEW", "", "", nullptr, 0) ? "OK" : "NO");
                    continue;
                }
                if (op == "MATCHVIEW") {
                    std::vector<unsigned> rendered(320 * 180), reference(320 * 180);
                    std::array<char,193> body{};
                    const bool ok = group_ui("protectedRoom", "LASTBODY", "nativePrivateTranscript", "",
                                             body.data(), body.size()) &&
                                    group_ui("protectedRoom", "VIEWBYTES", "nativePrivateTranscript", "",
                                             reinterpret_cast<char*>(rendered.data()), unsigned(rendered.size()*4)) &&
                                    classic_private_balloon::draw(body.data(), 220, 160, reference) &&
                                    rendered == reference && preservedOutput(owner, c, argv[3]);
                    SecureZeroMemory(rendered.data(), rendered.size()*4);
                    SecureZeroMemory(reference.data(), reference.size()*4);
                    SecureZeroMemory(body.data(),body.size());
                    reply(ok ? "OK" : "NO");
                    continue;
                }
                if (op == "BALLOON") {
                    std::array<char, 193> body{};
                    std::vector<std::uint32_t> privateSurface(classic_private_balloon::width *
                                                              classic_private_balloon::height);
                    struct WipeFrame {
                        std::array<char, 193> &body;
                        std::vector<std::uint32_t> &pixels;
                        ~WipeFrame() {
                            SecureZeroMemory(body.data(), body.size());
                            SecureZeroMemory(pixels.data(), pixels.size() * sizeof(std::uint32_t));
                        }
                    } wipe{body, privateSurface};
                    const bool ok = group_ui("protectedRoom", "LASTBODY", "nativePrivateTranscript", "",
                                             body.data(), body.size()) &&
                                    checkPrivateBalloon(owner, body.data()) &&
                                    classic_private_balloon::draw(body.data(), 185, 77, privateSurface) &&
                                    preservedOutput(owner, c, argv[3]);
                    reply(ok ? "OK" : "NO");
                    continue;
                }
#endif
                if (op == "EMPTYPOSE") {
                    reply(skipsEmptyDrawing() ? "OK" : "NO");
                    continue;
                }
                if (op == "REFERENCE" || op == "MATCHPOSE") {
                    const int face = atoi(word().c_str()), torso = atoi(word().c_str());
                    std::array<unsigned, classic_pose::side * classic_pose::side> pixels{};
                    if (!drawRegisteredBolo(face, torso, pixels))
                        reply("NONE");
                    else if (op == "MATCHPOSE") {
                        std::array<unsigned, classic_pose::side * classic_pose::side> actual{};
                        const bool received =
                            group_ui("protectedRoom", "POSEBYTES", "nativePrivateTranscript", "",
                                     reinterpret_cast<char *>(actual.data()), sizeof(actual));
                        bool same = received;
                        for (size_t i = 0; i < pixels.size(); ++i)
                            if (((pixels[i] ^ actual[i]) & 0xffffffu) != 0)
                                same = false;
                        reply(same ? "OK" : "NO");
                    } else {
                        unsigned h = 2166136261u;
                        for (auto color : pixels)
                            h = (h ^ (color & 0xffffffu)) * 16777619u;
                        reply(std::to_string(h));
                    }
                    continue;
                }
#endif
                if (op == "RUNTIME")
                    reply(deployedRuntime() ? "OK" : "NO");
                else if (op == "READY")
                    reply(c.registered ? "OK" : "NO");
                else if (op == "DEV") {
                    c.ShowDeviceReview(&owner);
                    reply("OK");
                } else if (op == "GROUP") {
                    id = word();
                    c.ShowProtectedRoom(&owner, id.c_str());
                    reply("OK");
                } else if (op == "CALLOK") {
                    id = word();
                    reply(c.CanCall(id.c_str()) ? "OK" : "NO");
                } else if (op == "CALL") {
                    id = word();
                    c.holdMediaKey = true;
                    reply(c.ShowRoomCall(&owner, id.c_str()) ? "OK" : "NO");
                } else if (op == "MEDIA") {
                    reply(std::to_string(c.mediaAcks) + " " + std::to_string(c.mediaCandidates) + " " +
                          std::to_string(c.mediaKeys));
                } else if (op == "PART") {
                    id = word();
                    reply(c.QueueLine(("PART " + id + "\r\n").c_str()) ? "OK" : "NO");
                } else if (op == "JOIN") {
                    id = word();
                    reply(c.QueueLine(("JOIN " + id + "\r\n").c_str()) ? "OK" : "NO");
                } else if (op == "CHECK") {
                    id = word();
                    reply(!c.QueueLine(("PRIVMSG " + id + " :MFC confidential raw\r\n").c_str()) ? "OK"
                                                                                                 : "NO");
                } else if (op == "SECURITY")
                    reply(c.securityTransition(word()) ? "OK" : "NO");
                else if (op == "PROJECTION")
                    reply(c.redactionProbe() ? "OK" : "NO");
                else if (op == "FENCE") {
                    c.fence = 0;
                    reply(c.QueueLine("PING :mfc-test-wire-fence\r\n") ? "OK" : "NO");
                } else if (op == "FENCED")
                    reply(c.fence ? "OK" : "NO");
                else if (op == "HOLD") {
                    c.armHold = true;
                    reply("OK");
                } else if (op == "BLOCKED")
                    reply(c.sawBlocked ? "OK" : "NO");
                else if (op == "REVOKED")
                    reply(c.revoked && !c.AuthenticatedAccount() ? "OK" : "NO");
                else if (op == "LEAVE")
                    reply(c.QueueLine("PART #MfC\r\n") ? "OK" : "NO");
                else if (op == "REDACTED")
                    reply(std::to_string(c.redacted));
                else if (op == "QUIT") {
                    finished = true;
                    reply("OK");
                } else {
                    which = word();
                    id = word();
                    val = ln;
                    char out[8192]{};
                    const auto who = which == "d" ? "onyxDeviceReview" : which == "c" ? "roomCall" : "protectedRoom";
                    const bool ok = group_ui(who, op.c_str(), id.c_str(), val.c_str(), out, sizeof(out));
                    reply(ok ? ((op == "TEXT" || op=="POSEHASH" || op=="PAIRHASH") ? std::string(out) : "OK") : "NO");
                }
            }
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 4, QS_ALLINPUT);
    }
    c.Close();
    AfxGetThread()->m_pMainWnd = nullptr;
    return finished && !c.failed ? 0 : 6;
}
