// Scripting in the Windows client: the client's side of comic_script::Host.
#include "../portable-client/scripting.h"
#include "../portable-client/sysinfo.h"
#include "../portable-client/floodguard.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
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

extern char* SzControlLess(char* szInput, CDWordArray* prgdwFormatting);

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

// ---------------------------------------------------------------- macros
// Comic Chat 2.5 had ten macros (Alt+0 to Alt+9). They are gone: the first
// time scripts start, the saved ones become aliases in macros.mrc.

std::wstring wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0);
    std::wstring out(size_t(size > 0 ? size : 0), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), int(text.size()), &out[0], size);
    return out;
}

// The alias each saved macro becomes: its name, lowercased, with anything
// but letters, digits, _ and - dropped ("Say Hi!" -> say_hi).
std::vector<std::string> macroAliases() {
    std::vector<std::string> names(NMACROS);
    for (int slot = 0; slot < NMACROS; ++slot) {
        const CMacro& macro = theApp.m_macros[slot];
        if (!macro.m_bDefined) continue;
        std::string name;
        for (const char c : std::string((LPCSTR)macro.m_strName)) {
            const unsigned char u = static_cast<unsigned char>(c);
            if (u < 0x80 && (isalnum(u) || c == '_' || c == '-')) name += char(tolower(u));
            else if (!name.empty() && name.back() != '_') name += '_';
        }
        while (!name.empty() && name.back() == '_') name.pop_back();
        if (name.empty() || isdigit(static_cast<unsigned char>(name[0]))) name = "macro" + std::to_string(slot) + (name.empty() ? "" : "_" + name);
        for (int earlier = 0; earlier < slot; ++earlier)
            if (names[size_t(earlier)] == name) name += "_" + std::to_string(slot);
        names[size_t(slot)] = name;
    }
    return names;
}

// One macro line as a script command. Typed text is said; a line starting
// with / is a command. %Nickname% (the member) becomes $1 and %Room% the
// room; words that would mean something in a script are kept as text.
std::string macroLine(std::string line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos) return {};
    line.erase(0, start);
    const bool command = line[0] == '/';
    if (command) line.erase(0, line.find_first_not_of('/'));
    std::string out;
    size_t at = 0;
    while (at < line.size()) {
        const size_t space = line.find(' ', at);
        std::string word = line.substr(at, space == std::string::npos ? std::string::npos : space - at);
        at = space == std::string::npos ? line.size() : space + 1;
        // A word becomes pieces joined with $+: plain text, and $1, $active
        // or $chr(n) for the member, the room and characters scripts treat
        // specially.
        std::vector<std::string> pieces;
        std::string plainText;
        auto piece = [&](const std::string& p) {
            if (!plainText.empty()) pieces.push_back(plainText);
            plainText.clear();
            pieces.push_back(p);
        };
        for (size_t pos = 0; pos < word.size();) {
            if (word.compare(pos, 10, "%Nickname%") == 0) { piece("$1"); pos += 10; continue; }
            if (word.compare(pos, 6, "%Room%") == 0) { piece("$active"); pos += 6; continue; }
            const char c = word[pos++];
            if (c == '$' || c == '%' || c == '#' || c == '{' || c == '}' || c == '|')
                piece("$chr(" + std::to_string(int(static_cast<unsigned char>(c))) + ")");
            else
                plainText += c;
        }
        if (!plainText.empty()) pieces.push_back(plainText);
        std::string converted;
        for (const auto& p : pieces) converted += (converted.empty() ? "" : " $+ ") + p;
        if (!out.empty()) out += ' ';
        out += converted;
    }
    if (out.empty()) return {};
    return command ? out : "say " + out;
}

void convertMacros(const std::string& folder) {
    DWORD done = 0, size = sizeof(done);
    if (RegGetValueA(HKEY_CURRENT_USER, szRootRegKeyName, "MacrosConverted", RRF_RT_REG_DWORD, nullptr, &done, &size) == ERROR_SUCCESS && done)
        return;
    const std::vector<std::string> names = macroAliases();
    std::string script =
        "; Your Comic Chat macros, now script aliases. Type /name in a room to run one;\n"
        "; Automation rules that ran a macro run its alias. $1 is the member it is for.\n"
        "; Edit freely: this file is yours, and Comic Chat will not write it again.\n";
    bool any = false;
    for (int slot = 0; slot < NMACROS; ++slot) {
        const CMacro& macro = theApp.m_macros[slot];
        if (!macro.m_bDefined || names[size_t(slot)].empty()) continue;
        std::vector<char> text((LPCSTR)macro.m_strValue, (LPCSTR)macro.m_strValue + macro.m_strValue.GetLength() + 1);
        const char* plain = SzControlLess(text.data(), nullptr);
        const std::string body = plain ? plain : "";
        script += "\n; Alt+" + std::to_string(slot) + ": " + std::string((LPCSTR)macro.m_strName) + "\nalias " + names[size_t(slot)] + " {\n";
        size_t from = 0;
        while (from <= body.size()) {
            const size_t end = body.find('\n', from);
            const std::string line = macroLine(body.substr(from, end == std::string::npos ? std::string::npos : end - from));
            if (!line.empty()) script += "  " + line + "\n";
            if (end == std::string::npos) break;
            from = end + 1;
        }
        script += "}\n";
        any = true;
    }
    if (!any) return;
    std::error_code error;
    const std::filesystem::path where(wide(folder));
    std::filesystem::create_directories(where, error);
    const std::filesystem::path file = where / L"macros.mrc";
    if (!std::filesystem::exists(file, error)) {
        FILE* out = _wfopen(file.c_str(), L"wb");
        if (!out) return;
        const bool written = fwrite(script.data(), 1, script.size(), out) == script.size();
        fclose(out);
        if (!written) return;
    }
    done = 1;
    RegSetKeyValueA(HKEY_CURRENT_USER, szRootRegKeyName, "MacrosConverted", REG_DWORD, &done, sizeof(done));
}

} // namespace

comic_script::Manager* Scripts() { return manager.get(); }

namespace {
// Menu command ids in use: ID_SCRIPT_MENU_FIRST + index -> the manager's id.
std::vector<int> menuIds;
const ULONG_PTR commandsMenuMark = 0x53434D44;  // "SCMD": View > Script Commands

void appendItems(HMENU into, const std::vector<comic_script::MenuItem>& items) {
    for (const auto& item : items) {
        if (item.separator) {
            AppendMenuW(into, MF_SEPARATOR, 0, nullptr);
        } else if (item.id == 0) {
            HMENU sub = CreatePopupMenu();
            appendItems(sub, item.children);
            AppendMenuW(into, MF_POPUP | MF_STRING, UINT_PTR(sub), wide(item.label).c_str());
        } else if (ID_SCRIPT_MENU_FIRST + menuIds.size() <= ID_SCRIPT_MENU_LAST) {
            const UINT id = UINT(ID_SCRIPT_MENU_FIRST + menuIds.size());
            menuIds.push_back(item.id);
            AppendMenuW(into, MF_STRING, id, wide(item.label).c_str());
        }
    }
}

bool appendScriptItems(HMENU popup, const char* kind, const char* nick) {
    if (!manager) return false;
    std::vector<comic_script::MenuItem> items;
    try {
        std::vector<std::string> selection;
        if (nick && *nick) selection.push_back(nick);
        items = manager->menu(kind, selection, host.activeChannel());
    } catch (...) {
        return false;
    }
    if (items.empty()) return false;
    if (GetMenuItemCount(popup) > 0) AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    appendItems(popup, items);
    return true;
}
} // namespace

void ScriptsAppendMenu(CMenu* popup, const char* kind, const char* nick) {
    if (!popup) return;
    menuIds.clear();
    appendScriptItems(popup->GetSafeHmenu(), kind, nick);
}

void ScriptsInitMenuPopup(CMenu* popup) {
    if (!popup) return;
    HMENU menu = popup->GetSafeHmenu();
    MENUINFO info = {sizeof(info), MIM_MENUDATA};
    GetMenuInfo(menu, &info);
    if (info.dwMenuData != commandsMenuMark) {
        if (popup->GetMenuItemCount() != 1 || popup->GetMenuItemID(0) != ID_SCRIPT_MENU_HOLDER) return;
        info.dwMenuData = commandsMenuMark;
        SetMenuInfo(menu, &info);
    }
    while (popup->GetMenuItemCount() > 0) popup->DeleteMenu(0, MF_BYPOSITION);
    menuIds.clear();
    if (!appendScriptItems(menu, "menubar", nullptr))
        AppendMenuW(menu, MF_STRING | MF_GRAYED, ID_SCRIPT_MENU_HOLDER, L"(No script commands)");
}

void ScriptsRunMenuCommand(UINT id) {
    if (!manager || id < ID_SCRIPT_MENU_FIRST || id - ID_SCRIPT_MENU_FIRST >= menuIds.size()) return;
    const int scriptId = menuIds[id - ID_SCRIPT_MENU_FIRST];
    try { manager->runMenu(scriptId); } catch (...) {}
}

void ScriptsRunMacro(const CString& name, const char* nick) {
    if (!manager) return;
    const std::vector<std::string> names = macroAliases();
    std::string alias;
    for (int slot = 0; slot < NMACROS && alias.empty(); ++slot)
        if (theApp.m_macros[slot].m_bDefined && theApp.m_macros[slot].m_strName == name) alias = names[size_t(slot)];
    if (alias.empty()) alias = std::string((LPCSTR)name);
    if (alias.empty() || alias.find_first_of(" \r\n") != std::string::npos) return;
    try {
        manager->alias(nick && *nick ? alias + " " + nick : alias);
    } catch (...) {}
}

void ScriptsStart(CWnd* timerOwner) {
    if (manager) return;
    const std::string folder = scriptsFolder();
    if (folder.empty()) return;
    try {
        convertMacros(folder);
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
