// The Windows client's Flood Protection and Scripts dialogs, and where flood
// settings are kept (the "Flood" value under the client's registry key).
#include "../portable/floodguard.h"
#include "../portable/scripting.h"
#include <algorithm>
#include <chrono>
#include <string>
#include <vector>
#include "stdafx.h"
#include "msgwnd.h"
#include "chat.h"
#include "conn.h"
#include "ircsock.h"
#include "mfcscript.h"

namespace {

using comic_flood::Settings;

struct LimitRow {
    int Settings::*count;
    int Settings::*seconds;
    int most;
};

const LimitRow limits[] = {
    {&Settings::lines, &Settings::lineSeconds, 100},
    {&Settings::bytes, &Settings::byteSeconds, 100000},
    {&Settings::repeats, &Settings::repeatSeconds, 100},
    {&Settings::spam, &Settings::spamSeconds, 100},
    {&Settings::ctcps, &Settings::ctcpSeconds, 100},
    {&Settings::nicks, &Settings::nickSeconds, 100},
    {&Settings::cycles, &Settings::cycleSeconds, 100},
    {&Settings::roomLines, &Settings::roomSeconds, 1000},
};

Settings floodSettings;
bool floodLoaded = false;

// The Automation page keeps on/off and the line limit in the old way; they
// stay in step with the full settings.
void fromLegacy(Settings& settings) {
    settings.enabled = (theApp.m_uFloodFlags & FLOOD_IGNORE) != 0;
    if (theApp.m_uFloodCount > 1) settings.lines = theApp.m_uFloodCount;
    if (theApp.m_uFloodInterval > 0) settings.lineSeconds = theApp.m_uFloodInterval;
}

void toLegacy(const Settings& settings) {
    if (settings.enabled) theApp.m_uFloodFlags |= FLOOD_IGNORE;
    else theApp.m_uFloodFlags &= ~FLOOD_IGNORE;
    theApp.m_uFloodCount = UCHAR(std::clamp(settings.lines, 2, 255));
    theApp.m_uFloodInterval = UCHAR(std::clamp(settings.lineSeconds, 1, 255));
}

void loadFlood() {
    floodLoaded = true;
    char text[512] = {};
    DWORD size = sizeof(text);
    if (RegGetValueA(HKEY_CURRENT_USER, szRootRegKeyName, "Flood", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
        floodSettings = comic_flood::load(text);
    fromLegacy(floodSettings);
}

void saveFlood() {
    const std::string text = comic_flood::save(floodSettings);
    RegSetKeyValueA(HKEY_CURRENT_USER, szRootRegKeyName, "Flood", REG_SZ, text.c_str(), DWORD(text.size() + 1));
}

// Every connection's guard takes the new settings at once.
void applyFlood() {
    for (int index = 0; index < ConnectionCount(); ++index) {
        CServerConnection* conn = ConnectionAt(index);
        if (conn && conn->m_sock) conn->m_sock->Flood().settings() = floodSettings;
    }
}

CString fromUtf8(const std::string& text) {
    const int wide = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), int(text.size()), nullptr, 0);
    if (wide <= 0) return CString(text.c_str());
    std::wstring buffer(size_t(wide), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), int(text.size()), &buffer[0], wide);
    return CString(buffer.c_str());
}

std::string toUtf8(const CString& text) {
    const CStringW wide(text);
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide, wide.GetLength(), nullptr, 0, nullptr, nullptr);
    std::string out(size_t((std::max)(size, 0)), '\0');
    if (size > 0) WideCharToMultiByte(CP_UTF8, 0, wide, wide.GetLength(), &out[0], size, nullptr, nullptr);
    return out;
}

void openPath(const std::string& path) {
    const CStringW wide(fromUtf8(path));
    ShellExecuteW(nullptr, L"open", wide, nullptr, nullptr, SW_SHOWNORMAL);
}

// A script opens for editing in Notepad, since .py and .js files may run
// instead when opened.
void editPath(const std::string& path) {
    const CStringW wide(fromUtf8(path));
    const CStringW quoted = L"\"" + wide + L"\"";
    ShellExecuteW(nullptr, L"open", L"notepad.exe", quoted, nullptr, SW_SHOWNORMAL);
}

/////////////////////////////////////////////////////////////////////////////

class CFloodDlg : public CDialog {
public:
    explicit CFloodDlg(CWnd* parent) : CDialog(IDD_FLOODDLG, parent) {}

protected:
    BOOL OnInitDialog() override {
        CDialog::OnInitDialog();
        Fill(floodSettings);
        RefreshIgnores();
        SetTimer(1, 1000, nullptr);
        return TRUE;
    }
    void OnOK() override {
        Settings settings = floodSettings;
        settings.enabled = IsDlgButtonChecked(IDC_FLOOD_ENABLED) == BST_CHECKED;
        settings.pace = IsDlgButtonChecked(IDC_FLOOD_PACE) == BST_CHECKED;
        for (int row = 0; row < int(std::size(limits)); ++row) {
            settings.*limits[row].count = Number(IDC_FLOOD_C0 + row, 1, limits[row].most);
            settings.*limits[row].seconds = Number(IDC_FLOOD_S0 + row, 1, row == 0 ? 255 : 3600);
        }
        settings.newcomerSeconds = Number(IDC_FLOOD_NEWCOMER, 0, 3600);
        settings.ignoreMinutes = Number(IDC_FLOOD_MINUTES, 1, 1440);
        floodSettings = comic_flood::load(comic_flood::save(settings));
        toLegacy(floodSettings);
        saveFlood();
        applyFlood();
        CDialog::OnOK();
    }
    afx_msg void OnTimer(UINT_PTR) { RefreshIgnores(); }
    afx_msg void OnDestroy() {
        KillTimer(1);
        CDialog::OnDestroy();
    }
    afx_msg void OnEnabled() { EnableLimits(IsDlgButtonChecked(IDC_FLOOD_ENABLED) == BST_CHECKED); }
    afx_msg void OnDefaults() { Fill(Settings{}); }
    afx_msg void OnRemove() {
        CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_FLOOD_IGNORES));
        const int count = list->GetSelCount();
        if (count <= 0) return;
        std::vector<int> chosen(static_cast<size_t>(count));
        list->GetSelItems(count, chosen.data());
        for (int index : chosen)
            if (index < int(masks_.size())) serverConn.Flood().unignore(masks_[size_t(index)]);
        RefreshIgnores();
    }
    afx_msg void OnClear() {
        serverConn.Flood().clearIgnores();
        RefreshIgnores();
    }
    afx_msg void OnSelection() { GetDlgItem(IDC_FLOOD_REMOVE)->EnableWindow(SelectedCount() > 0); }
    DECLARE_MESSAGE_MAP()

private:
    std::vector<std::string> masks_;

    int Number(int id, int least, int most) {
        BOOL ok = FALSE;
        const int value = int(GetDlgItemInt(id, &ok, FALSE));
        return std::clamp(ok ? value : least, least, most);
    }
    void Fill(const Settings& settings) {
        CheckDlgButton(IDC_FLOOD_ENABLED, settings.enabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(IDC_FLOOD_PACE, settings.pace ? BST_CHECKED : BST_UNCHECKED);
        for (int row = 0; row < int(std::size(limits)); ++row) {
            SetDlgItemInt(IDC_FLOOD_C0 + row, UINT(settings.*limits[row].count), FALSE);
            SetDlgItemInt(IDC_FLOOD_S0 + row, UINT(settings.*limits[row].seconds), FALSE);
        }
        SetDlgItemInt(IDC_FLOOD_NEWCOMER, UINT(settings.newcomerSeconds), FALSE);
        SetDlgItemInt(IDC_FLOOD_MINUTES, UINT(settings.ignoreMinutes), FALSE);
        EnableLimits(settings.enabled);
    }
    void EnableLimits(bool on) {
        for (int id = IDC_FLOOD_C0; id <= IDC_FLOOD_MINUTES; ++id)
            if (CWnd* control = GetDlgItem(id)) control->EnableWindow(on);
    }
    int SelectedCount() {
        return masks_.empty() ? 0 : static_cast<CListBox*>(GetDlgItem(IDC_FLOOD_IGNORES))->GetSelCount();
    }
    void RefreshIgnores() {
        CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_FLOOD_IGNORES));
        std::vector<std::string> chosen;
        for (int index = 0; index < int(masks_.size()); ++index)
            if (list->GetSel(index) > 0) chosen.push_back(masks_[size_t(index)]);
        list->ResetContent();
        masks_.clear();
        const auto now = comic_flood::Clock::now();
        for (const auto& ignore : serverConn.Flood().ignores(now)) {
            CString when("until removed");
            if (ignore.until) {
                const long long left = std::chrono::duration_cast<std::chrono::seconds>(*ignore.until - now).count();
                if (left >= 60) when.Format("%lld min left", (left + 59) / 60);
                else when.Format("%lld s left", (std::max)(left, 0LL));
            }
            CString line;
            line.Format("%s - %s (%s)", ignore.mask.c_str(), ignore.reason.c_str(), (LPCSTR)when);
            const int index = list->AddString(line);
            masks_.push_back(ignore.mask);
            if (std::find(chosen.begin(), chosen.end(), ignore.mask) != chosen.end()) list->SetSel(index, TRUE);
        }
        if (masks_.empty()) list->AddString("Nobody is ignored.");
        GetDlgItem(IDC_FLOOD_CLEAR)->EnableWindow(!masks_.empty());
        OnSelection();
    }
};

BEGIN_MESSAGE_MAP(CFloodDlg, CDialog)
    ON_WM_TIMER()
    ON_WM_DESTROY()
    ON_BN_CLICKED(IDC_FLOOD_ENABLED, OnEnabled)
    ON_BN_CLICKED(IDC_FLOOD_DEFAULTS, OnDefaults)
    ON_BN_CLICKED(IDC_FLOOD_REMOVE, OnRemove)
    ON_BN_CLICKED(IDC_FLOOD_CLEAR, OnClear)
    ON_LBN_SELCHANGE(IDC_FLOOD_IGNORES, OnSelection)
END_MESSAGE_MAP()

/////////////////////////////////////////////////////////////////////////////

class CScriptNewDlg : public CDialog {
public:
    explicit CScriptNewDlg(CWnd* parent) : CDialog(IDD_SCRIPTNEW, parent) {}
    CString m_name, m_language;

protected:
    BOOL OnInitDialog() override {
        CDialog::OnInitDialog();
        CComboBox* languages = static_cast<CComboBox*>(GetDlgItem(IDC_SCRIPT_LANGUAGE));
        for (const auto& language : comic_script::languages()) languages->AddString(language.c_str());
        languages->SetCurSel(0);
        static_cast<CEdit*>(GetDlgItem(IDC_SCRIPT_NAME))->SetCueBanner(L"such as greeter");
        return TRUE;
    }
    void OnOK() override {
        GetDlgItemText(IDC_SCRIPT_NAME, m_name);
        GetDlgItemText(IDC_SCRIPT_LANGUAGE, m_language);
        m_name.Trim();
        if (m_name.IsEmpty()) {
            GetDlgItem(IDC_SCRIPT_NAME)->SetFocus();
            return;
        }
        CDialog::OnOK();
    }
};

class CScriptsDlg : public CDialog {
public:
    CScriptsDlg(CWnd* parent, comic_script::Manager& scripts) : CDialog(IDD_SCRIPTSDLG, parent), scripts_(scripts) {}

protected:
    BOOL OnInitDialog() override {
        CDialog::OnInitDialog();
        CListCtrl* list = List();
        list->SetExtendedStyle(LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        CRect area;
        list->GetClientRect(&area);
        const int width = area.Width();
        list->InsertColumn(0, "Script", LVCFMT_LEFT, width * 45 / 100);
        list->InsertColumn(1, "Language", LVCFMT_LEFT, width * 20 / 100);
        list->InsertColumn(2, "Status", LVCFMT_LEFT, width * 35 / 100 - GetSystemMetrics(SM_CXVSCROLL));
        ::SetDlgItemTextW(m_hWnd, IDC_SCRIPT_WHERE, CStringW(L"Scripts folder: ") + CStringW(fromUtf8(scripts_.folder())));
        Refresh();
        Update();
        SetTimer(1, 1000, nullptr);
        return TRUE;
    }
    afx_msg void OnTimer(UINT_PTR) { Refresh(); }
    afx_msg void OnDestroy() {
        KillTimer(1);
        CDialog::OnDestroy();
    }
    afx_msg void OnItemChanged(NMHDR* header, LRESULT* result) {
        *result = 0;
        const NMLISTVIEW* change = reinterpret_cast<NMLISTVIEW*>(header);
        if (filling_ || !(change->uChanged & LVIF_STATE)) return;
        if ((change->uNewState & LVIS_STATEIMAGEMASK) != (change->uOldState & LVIS_STATEIMAGEMASK) &&
            change->iItem >= 0 && change->iItem < int(names_.size())) {
            scripts_.setEnabled(names_[size_t(change->iItem)], List()->GetCheck(change->iItem) != FALSE);
            Refresh();
        }
        Update();
    }
    afx_msg void OnDoubleClick(NMHDR*, LRESULT* result) {
        *result = 0;
        OnEdit();
    }
    afx_msg void OnNew() {
        CScriptNewDlg ask(this);
        if (ask.DoModal() != IDOK) return;
        std::string error;
        const std::string made = scripts_.create(toUtf8(ask.m_name), std::string((LPCSTR)ask.m_language), error);
        if (made.empty()) {
            ChatMessageWindow(m_hWnd, fromUtf8(error), "New Script", MB_OK | MB_ICONWARNING);
            return;
        }
        Refresh();
        for (int index = 0; index < int(names_.size()); ++index)
            if (names_[size_t(index)] == made) List()->SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        editPath(scripts_.path(made));
    }
    afx_msg void OnEdit() {
        const std::string name = Selected();
        if (!name.empty()) editPath(scripts_.path(name));
    }
    afx_msg void OnReload() {
        const std::string name = Selected();
        if (!name.empty()) scripts_.reload(name);
        Refresh();
    }
    afx_msg void OnReloadAll() {
        scripts_.reload();
        Refresh();
    }
    afx_msg void OnRemove() {
        const std::string name = Selected();
        if (name.empty()) return;
        CString question;
        question.Format("Delete %s? This cannot be undone.", (LPCSTR)fromUtf8(name));
        if (ChatMessageWindow(m_hWnd, question, "Remove Script", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        scripts_.remove(name);
        Refresh();
    }
    afx_msg void OnFolder() {
        CreateDirectoryW(CStringW(fromUtf8(scripts_.folder())), nullptr);
        openPath(scripts_.folder());
    }
    DECLARE_MESSAGE_MAP()

private:
    comic_script::Manager& scripts_;
    std::vector<std::string> names_;
    bool filling_ = false;

    CListCtrl* List() { return static_cast<CListCtrl*>(GetDlgItem(IDC_SCRIPT_LIST)); }
    std::string Selected() {
        const int index = List()->GetNextItem(-1, LVNI_SELECTED);
        return index >= 0 && index < int(names_.size()) ? names_[size_t(index)] : std::string();
    }
    void Update() {
        const BOOL any = !Selected().empty();
        for (int id : {IDC_SCRIPT_EDIT, IDC_SCRIPT_RELOAD, IDC_SCRIPT_REMOVE}) GetDlgItem(id)->EnableWindow(any);
    }
    void Refresh() {
        filling_ = true;
        CListCtrl* list = List();
        const auto all = scripts_.scripts();
        bool same = all.size() == names_.size();
        for (size_t at = 0; same && at < all.size(); ++at) same = all[at].name == names_[at];
        if (!same) {
            const std::string chosen = Selected();
            list->DeleteAllItems();
            names_.clear();
            for (const auto& info : all) {
                const int index = list->InsertItem(int(names_.size()), fromUtf8(info.name));
                names_.push_back(info.name);
                if (info.name == chosen) list->SetItemState(index, LVIS_SELECTED, LVIS_SELECTED);
            }
        }
        for (size_t index = 0; index < all.size(); ++index) {
            const int item = int(index);
            if (list->GetCheck(item) != BOOL(all[index].enabled)) list->SetCheck(item, all[index].enabled);
            list->SetItemText(item, 1, all[index].language.c_str());
            list->SetItemText(item, 2, fromUtf8(all[index].status));
        }
        filling_ = false;

        std::string text;
        for (const auto& line : scripts_.log()) text += line + "\r\n";
        const CString shown = fromUtf8(text);
        CString current;
        GetDlgItemText(IDC_SCRIPT_LOG, current);
        if (current != shown) {
            SetDlgItemText(IDC_SCRIPT_LOG, shown);
            CEdit* log = static_cast<CEdit*>(GetDlgItem(IDC_SCRIPT_LOG));
            log->LineScroll(log->GetLineCount());
        }
    }
};

BEGIN_MESSAGE_MAP(CScriptsDlg, CDialog)
    ON_WM_TIMER()
    ON_WM_DESTROY()
    ON_NOTIFY(LVN_ITEMCHANGED, IDC_SCRIPT_LIST, OnItemChanged)
    ON_NOTIFY(NM_DBLCLK, IDC_SCRIPT_LIST, OnDoubleClick)
    ON_BN_CLICKED(IDC_SCRIPT_NEW, OnNew)
    ON_BN_CLICKED(IDC_SCRIPT_EDIT, OnEdit)
    ON_BN_CLICKED(IDC_SCRIPT_RELOAD, OnReload)
    ON_BN_CLICKED(IDC_SCRIPT_RELOADALL, OnReloadAll)
    ON_BN_CLICKED(IDC_SCRIPT_REMOVE, OnRemove)
    ON_BN_CLICKED(IDC_SCRIPT_FOLDER, OnFolder)
END_MESSAGE_MAP()

} // namespace

comic_flood::Settings& FloodSettings() {
    if (!floodLoaded) loadFlood();
    return floodSettings;
}

void FloodSettingsChanged() {
    if (!floodLoaded) loadFlood();
    fromLegacy(floodSettings);
    saveFlood();
    applyFlood();
}

void ShowFloodDialog(CWnd* parent) {
    FloodSettings();
    CFloodDlg dialog(parent);
    dialog.DoModal();
}

void ShowScriptsDialog(CWnd* parent) {
    comic_script::Manager* scripts = Scripts();
    if (!scripts) {
        AfxMessageBox("Scripts could not start: the scripts folder is not available.", MB_OK | MB_ICONWARNING);
        return;
    }
    CScriptsDlg dialog(parent, *scripts);
    dialog.DoModal();
}
