// Scripting in the Windows client: the client's side of comic_script::Host.
#include "../portable-client/scripting.h"
#include "../portable-client/sysinfo.h"
#include "../portable-client/floodguard.h"
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include "stdafx.h"
#include "chat.h"
#include "chatdoc.h"
#include "ircproto.h"
#include "ui.h"
#include "status.h"
#include "conn.h"
#include "protsupp.h"
#include "mfcscript.h"
#include "../portable-client/version.h"

namespace {

bool oneLine(const std::string& text) {
    return text.find_first_of(std::string("\r\n\0", 3)) == std::string::npos;
}

bool sameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && _stricmp(a.c_str(), b.c_str()) == 0;
}

std::string utf8(const wchar_t* text) {
    if (!text || !*text) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out(size_t(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], size, nullptr, nullptr);
    return out;
}

class WindowsHost final : public comic_script::Host {
public:
    bool typing = false;  // echo during typed input shows the status window

    void say(const std::string& target, const std::string& text, bool action) override {
        if (!connected() || target.empty() || text.empty() || !oneLine(target + text)) return;
        CServerConnection* conn = CurrentConnection();
        // The open room shows it like your own line; a slash would be a command
        // and being away would ask whether you are back, so those go as is.
        if (sameName(target, activeChannel()) && text[0] != '/' && !(conn && conn->m_away)) {
            CString line(text.c_str());
            bChatSendText(line, action ? BM_ACTION : BM_SAY, TRUE);
            return;
        }
        raw("PRIVMSG " + target + " :" + (action ? "\001ACTION " + text + "\001" : text));
    }
    void notice(const std::string& target, const std::string& text) override {
        if (!target.empty() && oneLine(target + text)) raw("NOTICE " + target + " :" + text);
    }
    void raw(const std::string& line) override {
        if (!connected() || line.empty() || !oneLine(line)) return;
        CurrentSocket().QueuePacedLine((line + "\r\n").c_str());
    }
    void echo(const std::string& text) override {
        CIrcPrint ircPrint;
        ircPrint.SetFormat(PT_NOTINIT, NULL, ui::Tone::Text, 0, TRUE);
        AddToStatus(ircPrint, text.c_str());
        if (typing) theApp.ShowStatusWindow();
    }
    bool command(const std::string& line) override {
        if (line.size() < 2 || line[0] != '/' || !oneLine(line)) return false;
        std::string name = line.substr(1, line.find(' ') - 1);
        for (auto& c : name) c = char(tolower(static_cast<unsigned char>(c)));
        static const char* const own[] = {"msg", "query", "notice", "join", "j", "part", "leave", "nick", "topic",
                                          "away", "back", "whois", "invite", "kick", "me", "help"};
        const bool known = std::find_if(std::begin(own), std::end(own), [&](const char* n) { return name == n; }) !=
                           std::end(own);
        if (!known && !comic_sysinfo::isCommand(name) && !comic_flood::isCommand(name)) return false;
        CRoomInfo* proto = currentRoom ? currentRoom : GetDefaultProto();
        if (!proto) return false;
        std::vector<char> buffer(line.begin(), line.end());
        buffer.push_back('\0');
        proto->ProcessSlashCommand(buffer.data(), NULL, BM_SAY, FALSE);
        return true;
    }
    std::string me() const override {
        const char* nick = GetMyNickName();
        return nick ? nick : "";
    }
    std::string network() const override {
        CServerConnection* conn = CurrentConnection();
        return conn ? std::string((LPCSTR)conn->NetworkName()) : std::string();
    }
    std::string server() const override {
        CServerConnection* conn = CurrentConnection();
        return conn ? std::string((LPCSTR)conn->m_connectedServer) : std::string();
    }
    std::string activeChannel() const override {
        if (!currentRoom || currentRoom->GetConnectionStatus() != CX_INCHANNEL) return {};
        const char* name = DecodeChan(currentRoom->m_strChannel);
        return name ? name : "";
    }
    bool connected() const override { return CurrentConnection() && CurrentSocket().m_hSocket != INVALID_SOCKET; }
    std::string clientVersion() const override { return COMIC_CHAT_PRODUCT_VERSION " (Windows)"; }
};

WindowsHost host;
std::unique_ptr<comic_script::Manager> manager;
// The server whose line scripts are answering, so held replies go back to it.
CServerConnection* answering = nullptr;

std::string scriptsFolder() {
    wchar_t buffer[MAX_PATH * 2];
    DWORD length = GetEnvironmentVariableW(L"COMIC_CHAT_SCRIPTS_DIR", buffer, DWORD(std::size(buffer)));
    if (length > 0 && length < std::size(buffer)) return utf8(buffer);
    length = GetEnvironmentVariableW(L"APPDATA", buffer, DWORD(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer)) return {};
    return utf8(buffer) + "\\Comic Chat\\Scripts";
}

} // namespace

comic_script::Manager* Scripts() { return manager.get(); }

void ScriptsStart(CWnd* timerOwner) {
    if (manager) return;
    const std::string folder = scriptsFolder();
    if (folder.empty()) return;
    try {
        manager = std::make_unique<comic_script::Manager>(host, folder);
        manager->start();
    } catch (...) {
        manager.reset();
        return;
    }
    if (timerOwner) timerOwner->SetTimer(ID_SCRIPT_TICK, 50, nullptr);
}

void ScriptsStop() {
    if (!manager) return;
    try { manager->stop(); } catch (...) {}
    manager.reset();
}

BOOL ScriptsIncoming(const char* line) {
    if (!manager || !line) return FALSE;
    answering = CurrentConnection();
    std::string text(line);
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) text.pop_back();
    try {
        return manager->incoming(text) ? TRUE : FALSE;
    } catch (...) {
        return FALSE;
    }
}

void ScriptsLineDone() {
    if (!manager || !answering) return;
    answering = nullptr;
    try { manager->tick(); } catch (...) {}
}

BOOL ScriptsInput(const CString& text) {
    if (!manager || text.IsEmpty() || text.FindOneOf("\r\n") >= 0) return FALSE;
    host.typing = true;
    BOOL handled = FALSE;
    try {
        handled = manager->input(std::string((LPCSTR)text)) ? TRUE : FALSE;
    } catch (...) {}
    host.typing = false;
    return handled;
}

void ScriptsTick() {
    if (!manager) return;
    try { manager->tick(); } catch (...) {}
}

void ScriptsDisconnected() {
    if (!manager) return;
    try { manager->disconnected(); } catch (...) {}
}
