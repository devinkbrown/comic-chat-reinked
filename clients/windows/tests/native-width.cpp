// Exercise the original MFC collection, list control and on-disk notification format.
#include "stdafx.h"
#include "chat.h"
#include "userinfo.h"
#include "chatdoc.h"
#include "memblst.h"
#include "textcore.h"
#include "txtfntdg.h"
#include <mmsystem.h>
#include "mcithrd.h"
#include "dib.h"
#include "PageView.h"
#include "dlylddll.h"
#include "chat_ping.h"
#include "ui.h"
#include "ircproto.h"
#include "onyxcall.h"
#include <cmath>
#include <string>
#include <vector>
#include <ctime>
#include <thread>
#include <array>
#include <cstdio>
#include <memory>

void AddToMembersList(CUserInfo*, CChatDoc*);
int FindMemberListIndex(CUserInfo*, CChatDoc*);

namespace {
class TestDocument : public CChatDoc {};
class TestMembers : public CMemberList {};
class JoinedRoom : public CRoomInfo {
public:
    int GetConnectionStatus() override { return CX_INCHANNEL; }
};

class TestPageTooltip : public CPageView {
public:
    using CPageView::SetAvatarTooltipOwner;
};

bool tooltipOwner() {
    // HWND values assigned by Windows can fit in 32 bits even in a 64-bit process.
    // Check the full-width TOOLINFO representation before exercising the real control.
    const UINT_PTR marker = ~UINT_PTR{0} - 17;
    TOOLINFO info{sizeof(info)};
    info.uFlags = TTF_CENTERTIP;
    TestPageTooltip::SetAvatarTooltipOwner(info,reinterpret_cast<HWND>(marker));
    if (info.uId != marker || reinterpret_cast<UINT_PTR>(info.hwnd) != marker ||
        !(info.uFlags & TTF_CENTERTIP) || !(info.uFlags & TTF_IDISHWND)) return false;
    CWnd owner;
    if (!owner.CreateEx(0,AfxRegisterWndClass(0),"Tooltip fixture",WS_POPUP,0,0,40,40,nullptr,nullptr))
        return false;
    CToolTipCtrl tooltip;
    if (!tooltip.Create(&owner)) return false;
    TestPageTooltip::SetAvatarTooltipOwner(info,owner.GetSafeHwnd());
    char title[] = "Member";
    info.lpszText = title;
    if (!tooltip.SendMessage(TTM_ADDTOOL,0,reinterpret_cast<LPARAM>(&info))) return false;
    TOOLINFO stored{sizeof(stored)};
    stored.hwnd = owner.GetSafeHwnd();
    stored.uId = reinterpret_cast<UINT_PTR>(stored.hwnd);
    return tooltip.SendMessage(TTM_GETTOOLINFO,0,reinterpret_cast<LPARAM>(&stored)) != 0 &&
           (stored.uFlags & TTF_IDISHWND) && stored.uId == info.uId;
}

bool optionalModule() {
    char path[MAX_PATH];
    if (!GetFullPathName("width-module.dll",MAX_PATH,path,nullptr)) return false;
    HMODULE module = nullptr;
    if (ENSURE_LOADED(module,"missing-width-fixture.dll") || module) return false;
    std::array<int,4> results{};
    std::array<std::thread,4> callers;
    HANDLE start = CreateEvent(nullptr,TRUE,FALSE,nullptr);
    if (!start) return false;
    for (size_t i = 0; i < callers.size(); ++i) {
        callers[i] = std::thread([&,i] {
            WaitForSingleObject(start,INFINITE);
            results[i] = ENSURE_LOADED(module,path);
        });
    }
    SetEvent(start);
    for (auto& caller : callers) caller.join();
    CloseHandle(start);
    for (int result : results) if (!result) return false;
#ifdef _WIN64
    if (reinterpret_cast<UINT_PTR>(module) != 0x500000000ull) return false;
#endif
    if (module != GetModuleHandle(path) || !FreeLibrary(module) || GetModuleHandle(path)) return false;

    // The production wrappers retain their reference and resolved entry for the life of the process.
    if (!ENSURE_LOADED(g_hinstWinInet,path)) return false;
    const HMODULE retained = g_hinstWinInet;
    return retained == GetModuleHandle(path) && ENSURE_LOADED(g_hinstWinInet,path) &&
           g_hinstWinInet == retained && GetProcAddress(retained,"InternetCanonicalizeUrlA");
}

class CaptureRoom : public CRoomInfo {
public:
    CString frame;
    BOOL notice = FALSE;
    void SendMessageText(char* wire) override { frame = wire; }
    BOOL bChatSendPrivMesg(const char*, const char*, const char* text, char*, BOOL isNotice, USHORT) override {
        frame = text;
        notice = isNotice;
        return TRUE;
    }
};

class CaptureProto : public CIrcProto {
public:
    std::vector<CString> frames;
    void SendMessageText(char* wire) override { frames.push_back(wire); }
};

// Onyx member ranks from 005 PREFIX, and mode changes split to its MODES limit.
#ifdef COMIC_CHAT_HAS_ARMORTLS
extern "C" {
void cc_vox_encode(const int16_t* pcm, uint8_t* out);
void cc_vox_decode(const uint8_t* coded, int16_t* out);
size_t cc_vis_encode(const uint8_t* pixels, uint8_t* out);
bool cc_vis_decode(const uint8_t* coded, size_t length, uint8_t* out);
}

// Onyx call frames against vectors made separately with Python's hmac module,
// and the Cadence codecs the call window uses.
bool onyxCall() {
    auto hex = [](const std::vector<uint8_t>& bytes, size_t from, size_t count) {
        std::string text;
        char pair[3];
        for (size_t i = from; i < from + count && i < bytes.size(); ++i) {
            sprintf_s(pair, "%02x", bytes[i]);
            text += pair;
        }
        return text;
    };
    std::vector<uint8_t> master(32);
    for (int i = 0; i < 32; ++i) master[i] = static_cast<uint8_t>(i);
    const auto out = onyx_frame::Key(master, 0x01020304, true);
    const auto in = onyx_frame::Key(master, 0x01020304, false);
    if (hex(out, 0, 32) != "77f91feb80f24b3e225b295bfbb4880ba9ade64b88455df39ecc0d74bf6dd2ef" ||
        hex(in, 0, 32) != "576d466788b61c33b9e8ed4147025e00ca3b58f98e80cd82d6b6396ab006fda2")
        return false;
    std::vector<uint8_t> payload(480);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i * 7);
    const auto packet = onyx_frame::Pack(0x01020304, 7, 0x1122334455ull, 1, payload.data(), payload.size(), out);
    if (packet.size() != 519 || hex(packet, 503, 16) != "e0792cf780b2f7d77642aedac50b648e") return false;
    onyx_frame::Frame frame;
    if (!onyx_frame::Unpack(packet.data(), packet.size(), out, frame) || frame.stream != 0x01020304 ||
        frame.sequence != 7 || frame.kind != 1 || frame.size != 480 || memcmp(frame.payload, payload.data(), 480))
        return false;
    // The other direction's key, a changed byte, and sizes the profile forbids.
    if (onyx_frame::Unpack(packet.data(), packet.size(), in, frame)) return false;
    auto tampered = packet;
    tampered[40] ^= 1;
    if (onyx_frame::Unpack(tampered.data(), tampered.size(), out, frame)) return false;
    if (!onyx_frame::Pack(0x01020304, 1, 0, 1, payload.data(), 479, out).empty() ||
        !onyx_frame::Pack(0x01020304, 1, 0, 2, payload.data(), 10, out).empty() ||
        !onyx_frame::Pack(0, 1, 0, 1, payload.data(), 480, out).empty())
        return false;

    // A 440 Hz tone survives the voice codec.
    std::array<int16_t, 960> tone, heard;
    for (size_t i = 0; i < tone.size(); ++i)
        tone[i] = static_cast<int16_t>(8000 * std::sin(2 * 3.14159265358979 * 440 * static_cast<double>(i) / 48000));
    uint8_t coded[480];
    cc_vox_encode(tone.data(), coded);
    cc_vox_decode(coded, heard.data());
    double signal = 0, noise = 0;
    for (size_t i = 0; i < tone.size(); ++i) {
        signal += double(tone[i]) * tone[i];
        noise += double(tone[i] - heard[i]) * (tone[i] - heard[i]);
    }
    if (noise * 10 > signal) return false;

    // An 80x60 picture survives the video codec.
    std::array<uint8_t, 4800> picture, shown;
    for (size_t i = 0; i < picture.size(); ++i) picture[i] = static_cast<uint8_t>((i % 80) * 3 + (i / 80));
    std::array<uint8_t, 14400> video;
    const size_t size = cc_vis_encode(picture.data(), video.data());
    return size && size % 3 == 0 && cc_vis_decode(video.data(), size, shown.data()) && shown == picture;
}
#else
bool onyxCall() { return true; }     // calls are x64-only
#endif

bool serverSyntax() {
    CUserInfo classicOwner(".alice", nullptr), classicHost("@bob", nullptr);
    if (classicOwner.GetName() != "alice" || !classicOwner.IsOwner() ||
        classicHost.GetName() != "bob" || !classicHost.IsOperator() || classicHost.IsOwner()) return false;
    serverConn.NoteIsupport(":irc.test 005 Me PREFIX=(YQqov)*!.@+ CHANMODES=beI,k,l,imnpst MODES=1 :are supported");
    CUserInfo boss("*boss", nullptr), admin("!admin", nullptr), voice("+vee", nullptr), plain("carol", nullptr);
    if (boss.GetName() != "boss" || !boss.IsOwner() || admin.GetName() != "admin" || !admin.IsOwner() ||
        voice.GetName() != "vee" || !voice.CheckFlag(UF_HASVOICE) || voice.IsOperator() ||
        plain.GetName() != "carol" || plain.IsOperator()) return false;
    // multi-prefix stacks symbols, and ones this PREFIX omits still count.
    CUserInfo stacked("@+dana", nullptr), founder("~erin", nullptr), half("%finn", nullptr);
    if (stacked.GetName() != "dana" || !stacked.IsOperator() || !stacked.CheckFlag(UF_HASVOICE) ||
        founder.GetName() != "erin" || !founder.IsOwner() || half.GetName() != "finn" || !half.IsOperator() ||
        half.IsOwner()) return false;
    // Each rank has its own icon; losing one status leaves the others.
    CUserInfo hostess("@hostess", nullptr);
    if (boss.StatusImage() != 5 || admin.StatusImage() != 6 || classicOwner.StatusImage() != 7 ||
        founder.StatusImage() != 7 || hostess.StatusImage() != 1 || half.StatusImage() != 9 ||
        voice.StatusImage() != 10 || plain.StatusImage() != -1 || stacked.StatusImage() != 1 ||
        boss.StatusOrder() >= admin.StatusOrder() || stacked.StatusOrder() >= voice.StatusOrder()) return false;
    stacked.SetPrefixMode('o', FALSE);
    if (stacked.IsOperator() || !stacked.CheckFlag(UF_HASVOICE) || stacked.StatusImage() != 10) return false;
    half.SetPrefixMode('o', TRUE);
    half.SetPrefixMode('h', FALSE);
    if (!half.IsOperator() || half.StatusImage() != 1) return false;
    CaptureProto room;
    room.m_strChannel = "#fixture";
    // ChatSetMode compares with the current room's modes.
    auto* previous = currentRoom;
    currentRoom = &room;
    room.ChatSetMode(CM_MODERATED | CM_TOPICHOST | CM_USERLIMIT, 12, "");
    currentRoom = previous;
    return room.frames.size() == 3 && room.frames[0] == "MODE #fixture +t\r\n" &&
           room.frames[1] == "MODE #fixture +m\r\n" && room.frames[2] == "MODE #fixture +l 12\r\n";
}

bool chatWireWidths() {
    constexpr std::int64_t future = 4294967301;
    const CString request = classic_irc::ping_request(future);
    if (request != "\x01PING 4294967301\x01" ||
        classic_irc::ping_elapsed(" \t2147483648\x01", future) != 2147483653ll ||
        classic_irc::ping_elapsed("4294967301\x01", future + 3) != 3 ||
        classic_irc::ping_elapsed("+4294967301", future) != 0 ||
        classic_irc::ping_elapsed("4294967301", future - 2) != -2 ||
        classic_irc::ping_elapsed("9223372036854775808", future) ||
        classic_irc::ping_elapsed("42junk", future) || classic_irc::ping_elapsed("\x01", future))
        return false;
    if (!cui.bAllocOutBuff(4096)) return false;
    CaptureRoom room;
    room.m_strChannel = "#fixture";
    CUserInfo peer("TestMember", nullptr);
    room.ChatSetOperator(&peer, UM_HOST);
    if (room.frame != "MODE #fixture +o TestMember\r\n") return false;
    room.ReplyPing(&peer,"12345");
    if (room.frame != "\x01PING 12345\x01" || !room.notice) return false;
    const auto start = time(nullptr);
    room.ChatPingUser(&peer);
    const auto finish = time(nullptr);
    if (room.notice || !peer.CheckFlag(UF_REQUESTPING) || room.frame.Left(6) != "\x01PING ") return false;
    const auto elapsed = classic_irc::ping_elapsed(room.frame.GetString()+6,finish);
    return elapsed && *elapsed >= 0 && *elapsed <= finish - start;
}

bool memberList() {
    CWnd host;
    if (!host.CreateEx(0, AfxRegisterWndClass(0), "Member fixture", WS_POPUP, 0, 0, 40, 40, nullptr, nullptr))
        return false;
    TestMembers members;
    if (!members.m_MemberListBox.Create(WS_CHILD | LVS_REPORT, CRect(0,0,40,40), &host, 1))
        return false;
    TestDocument doc;
    JoinedRoom joined;
    CRoomInfo* previous = doc.m_proto;
    doc.m_proto = &joined;
    doc.m_memberList = &members;
    doc.m_bComicView = FALSE;
    auto member = std::make_unique<CUserInfo>("TestMember", nullptr);
    // On x64, require a real heap address whose high bits would be lost through LONG.
    const bool fullWidth = sizeof(void*) == sizeof(DWORD) ||
        reinterpret_cast<UINT_PTR>(member.get()) > MAXDWORD;
    AddToMembersList(member.get(), &doc);
    const bool ok = fullWidth && members.m_MemberListBox.GetItemCount() == 1 &&
        members.m_MemberListBox.GetItemData(0) == reinterpret_cast<DWORD_PTR>(member.get()) &&
        FindMemberListIndex(member.get(), &doc) == 0;
    doc.m_proto = previous;
    doc.m_memberList = nullptr;
    members.m_MemberListBox.DestroyWindow();
    return ok;
}

class TestPlayback : public CMciPlaybackThread {
public:
    bool playSilence() {
        // One short, silent 8-bit PCM sample. Use the real Windows MCI driver.
        static const BYTE wav[] = {
            'R','I','F','F', 38,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0,
            1,0,1,0, 0x40,0x1f,0,0, 0x40,0x1f,0,0, 1,0,8,0, 'd','a','t','a', 2,0,0,0,128,128
        };
        const char path[] = "width-silence.wav";
        CFile file;
        if (!file.Open(path, CFile::modeCreate | CFile::modeWrite)) return false;
        file.Write(wav,sizeof(wav));
        file.Close();
        CRITICAL_SECTION lock;
        InitializeCriticalSection(&lock);
        m_pCritSec = &lock;
        m_wnd.SetParentThread(this);
        const bool window = m_wnd.CreateEx(0, "static", "", WS_POPUP, 0,0,0,0, nullptr,nullptr) != FALSE;
        const bool opened = window && OnPlayMsg(MCI_DEVTYPE_WAVEFORM_AUDIO, path, FALSE);
        bool played = false;
        if (opened) {
            OnMCINotify(MCI_NOTIFY_SUCCESSFUL,m_id);
            played = m_bPlaying != FALSE;
            OnStopMsg();
        }
        if (window) m_wnd.DestroyWindow();
        DeleteCriticalSection(&lock);
        DeleteFile(path);
        return opened && played;
    }
};

bool fontRoundTrip = false;
UINT_PTR CALLBACK fontHook(HWND window, UINT message, WPARAM, LPARAM) {
    if (message == WM_INITDIALOG) PostMessage(window, WM_APP + 1, 0, 0);
    if (message != WM_APP + 1) return 0;
    CMyFontDialog controls;
    controls.Attach(window);
    LOGFONT desired{};
    lstrcpy(desired.lfFaceName, "Courier New");
    desired.lfHeight = -24;
    desired.lfWeight = FW_BOLD;
    desired.lfItalic = desired.lfUnderline = desired.lfStrikeOut = TRUE;
    desired.lfCharSet = RUSSIAN_CHARSET;
    controls.SetFontToUI(&desired);
    LOGFONT actual{};
    controls.GetFontFromUI(&actual);
    fontRoundTrip = !lstrcmpi(actual.lfFaceName,desired.lfFaceName) &&
        abs(actual.lfHeight - desired.lfHeight) <= 1 && actual.lfWeight == FW_BOLD &&
        actual.lfItalic && actual.lfUnderline && actual.lfStrikeOut && actual.lfCharSet == desired.lfCharSet;
    controls.Detach();
    PostMessage(window, WM_COMMAND, IDCANCEL, 0);
    return 1;
}

bool fontDialog() {
    LOGFONT initial{};
    lstrcpy(initial.lfFaceName, "Arial");
    initial.lfHeight = -16;
    CHOOSEFONT config{sizeof(config)};
    config.lpLogFont = &initial;
    config.Flags = CF_SCREENFONTS | CF_EFFECTS | CF_ENABLEHOOK | CF_INITTOLOGFONTSTRUCT;
    config.lpfnHook = fontHook;
    ChooseFont(&config);
    return fontRoundTrip && CommDlgExtendedError() == 0;
}

bool notifications() {
    CCDynaNotifs list;
    auto add = [&](const char* value) {
        CCNotif* item = new CCNotif;
        item->SetParam(g_uNickname, value);
        list.bAddNotif(item);
        return item;
    };
    CCNotif* last = add("Zebra");
    CCNotif* first = add("Alpha");
    CCNotif* equal = add("alpha");
    list.SetFlags(0);
    if (!list.bSortNotifs() || list.GetNotifsArray()[0] != equal ||
        list.GetNotifsArray()[1] != first || list.GetNotifsArray()[2] != last) return false;
    list.SetFlags(g_wSortDescending);
    return list.bSortNotifs() && list.GetNotifsArray()[0] == last &&
           list.GetNotifsArray()[1] == first && list.GetNotifsArray()[2] == equal;
}

bool persistedNotification() {
    // Version 1 registry bytes written by the original 32-bit client.
    std::array<BYTE,16> original = {1, 0, 0, 3, 1, 1, 'B', 'o', 'b', 0, 0, 0, 'I', 'R', 'C', 0};
    CCNotif item;
    if (item.UnSerialize(original.data(), original.size()) != original.size() ||
        item.GetParam(g_uNickname) != "Bob" || item.GetParam(g_uNetName) != "IRC") return false;
    std::array<char,16> output{};
    if (item.Serialize(output.data(), output.size()) != output.size() ||
        memcmp(output.data(), original.data(), output.size())) return false;
    for (int size = 0; size < original.size(); ++size) {
        CCNotif partial;
        if (partial.UnSerialize(original.data(), size)) return false;
    }
    return true;
}
}

int main() {
    CString name;
    name.Format("ComicChatWidth%lu", GetCurrentProcessId());
    HDESK desktop = CreateDesktop(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 1;
    if (!AfxWinInit(GetModuleHandle(nullptr),nullptr,GetCommandLineA(),SW_HIDE)) return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 2;
    if (!notifications()) return 3;
    if (!persistedNotification()) return 4;
    if (!memberList()) return 5;
    if (!fontDialog()) return 6;
    TestPlayback player;
    if (!player.playSilence()) return 7;
    if (!tooltipOwner()) return 8;
    if (!optionalModule()) return 9;
    if (!chatWireWidths()) return 10;
    if (!serverSyntax()) return 11;
    if (!onyxCall()) return 12;
    std::printf("Native %u-bit member identity, font dialog, MCI playback, tooltip identity, optional DLL loading, CTCP and MODE formatting, 005 member prefixes and MODES, Onyx call frames and codecs, notification sort and legacy registry round trip passed\n",
                static_cast<unsigned>(sizeof(void*)*8));
    return 0;
}
