#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <string>
#include "../resource.h"

// Build from a Visual Studio developer prompt:
// cl /EHsc /std:c++17 tests\windows-dpi.cpp user32.lib
// Run with an installed CChat.exe and a saved offline .ccc conversation.
struct Session {
    PROCESS_INFORMATION child{};
    HDESK desktop{};
    HWND frame{};
    RECT* suggested{};
    RECT* childItem{};
    ~Session() {
        if (child.hProcess) {
            // This isolated client must not persist the test's window geometry.
            TerminateProcess(child.hProcess, 0);
            WaitForSingleObject(child.hProcess, 2000);
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
        }
        if (suggested) VirtualFree(suggested, 0, MEM_RELEASE);
        if (desktop) CloseDesktop(desktop);
    }
};

static BOOL CALLBACK findFrame(HWND window, LPARAM data) {
    auto& session = *reinterpret_cast<Session*>(data);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != session.child.dwProcessId || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
        return TRUE;
    wchar_t title[256]{};
    GetWindowTextW(window, title, 256);
    if (wcsstr(title, L"Microsoft Chat") && wcsstr(title, L".ccc")) {
        session.frame = window;
        return FALSE;
    }
    return TRUE;
}

static bool openReplay(Session& session, const std::filesystem::path& executable,
                       const std::filesystem::path& replay) {
    std::wstring name = L"ComicChatDpiTest" + std::to_wstring(GetCurrentProcessId());
    session.desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!session.desktop) return false;
    STARTUPINFOW startup{sizeof(startup)};
    startup.lpDesktop = name.data();
    std::wstring command = L"\"" + executable.wstring() + L"\" \"" + replay.wstring() + L"\"";
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        executable.parent_path().c_str(), &startup, &session.child)) return false;
    for (int attempts = 0; attempts < 80 && !session.frame; ++attempts) {
        if (WaitForSingleObject(session.child.hProcess, 200) != WAIT_TIMEOUT) return false;
        EnumDesktopWindows(session.desktop, findFrame, reinterpret_cast<LPARAM>(&session));
    }
    return session.frame && AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(session.frame),
                                                        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

// WM_DPICHANGED carries a RECT pointer. Map the same low address at both ends
// so 32-bit children and system-marshalled messages both see a valid rectangle.
static bool allocateRectangles(Session& session) {
    for (ULONG_PTR address = 0x10000000; address < 0x70000000; address += 0x1000000) {
        void* local = VirtualAlloc(reinterpret_cast<void*>(address), sizeof(RECT), MEM_RESERVE | MEM_COMMIT,
                                   PAGE_READWRITE);
        if (!local) continue;
        void* remote = VirtualAllocEx(session.child.hProcess, local, sizeof(RECT), MEM_RESERVE | MEM_COMMIT,
                                     PAGE_READWRITE);
        if (remote == local) {
            session.suggested = static_cast<RECT*>(local);
            session.childItem = static_cast<RECT*>(remote);
            return true;
        }
        if (remote) VirtualFreeEx(session.child.hProcess, remote, 0, MEM_RELEASE);
        VirtualFree(local, 0, MEM_RELEASE);
    }
    return false;
}

struct ToolbarCheck {
    Session& session;
    int dpi, logicalWidth;
    int bars = 0, errors = 0;
};

static BOOL CALLBACK checkToolbar(HWND window, LPARAM data) {
    auto& check = *reinterpret_cast<ToolbarCheck*>(data);
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    if (_wcsicmp(name, TOOLBARCLASSNAMEW) || !IsWindowVisible(window)) return TRUE;
    const int buttons = static_cast<int>(SendMessage(window, TB_BUTTONCOUNT, 0, 0));
    if (buttons < 5) return TRUE;
    ++check.bars;
    const int expected = buttons == 5 ? 24 : check.logicalWidth >= 980 ? 31 : check.logicalWidth >= 800 ? 27 : 23;
    const int width = LOWORD(SendMessage(window, TB_GETBUTTONSIZE, 0, 0));
    if (abs(width - MulDiv(expected, check.dpi, 96)) > 1) ++check.errors;

    RECT bar{}, frame{};
    GetClientRect(window, &bar);
    GetClientRect(check.session.frame, &frame);
    for (int i = 0; i < buttons; ++i) {
        RECT item{};
        if (!SendMessage(window, TB_GETITEMRECT, i, reinterpret_cast<LPARAM>(check.session.childItem)) ||
            !ReadProcessMemory(check.session.child.hProcess, check.session.childItem, &item, sizeof(item), nullptr)) {
            ++check.errors;
            continue;
        }
        // Common Controls can place the button edge on its client's last border pixel.
        if (item.left < -1 || item.top < -1 || item.right > bar.right+1 || item.bottom > bar.bottom+1)
            ++check.errors;
        MapWindowPoints(window, check.session.frame, reinterpret_cast<POINT*>(&item), 2);
        if (item.left < -1 || item.top < -1 || item.right > frame.right+1 || item.bottom > frame.bottom+1)
            ++check.errors;
    }
    return TRUE;
}

static bool transition(Session& session, int dpi, int width, int height) {
    *session.suggested = {0, 0, width, height};
    if (!WriteProcessMemory(session.child.hProcess, session.childItem, session.suggested, sizeof(RECT), nullptr))
        return false;
    DWORD_PTR reply = 0;
    if (!SendMessageTimeout(session.frame, WM_DPICHANGED, MAKELONG(dpi, dpi),
                            reinterpret_cast<LPARAM>(session.suggested), SMTO_ABORTIFHUNG, 4000, &reply))
        return false;
    RECT client{};
    GetClientRect(session.frame, &client);
    ToolbarCheck check{session, dpi, MulDiv(client.right, 96, dpi)};
    EnumChildWindows(session.frame, checkToolbar, reinterpret_cast<LPARAM>(&check));
    std::printf("%d DPI, %d px: %d toolbars, %d geometry errors\n", dpi, width, check.bars, check.errors);
    return check.bars == 4 && check.errors == 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::fputs("Usage: windows-dpi.exe CChat.exe offline-conversation.ccc\n", stderr);
        return 2;
    }
    Session session;
    if (!openReplay(session, std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[2])) ||
        !allocateRectangles(session)) {
        std::fputs("Could not open a PerMonitorV2 saved conversation on the private desktop\n", stderr);
        return 1;
    }
    SendMessage(session.frame, WM_COMMAND, ID_VIEW_COMICS, 0);
    struct Display { int dpi, width, height; };
    constexpr Display displays[] = {{96,1280,800}, {120,1400,1000}, {144,1536,1200},
                                    {192,2048,1600}, {96,640,480}};
    bool passed = true;
    for (const auto& display : displays) {
        if (!transition(session, display.dpi, display.width, display.height)) passed = false;
    }
    return passed ? 0 : 1;
}
