// themedlg.cpp: the Customize Theme dialog.
#include "stdafx.h"
#include "chat.h"
#include "themedlg.h"

#include <commdlg.h>

namespace {

// Kept between uses, as the colour dialog's own custom colours.
COLORREF s_customColors[16] = {
    RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255),
    RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255),
    RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255),
    RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255),
};

const char kThemeFilter[] = "Chat themes (*.cctheme)|*.cctheme|All files (*.*)|*.*||";

// The preset list: the three modes, the presets, then the user's own.
const int kFirstPreset = 3;

}

CThemeDlg::CThemeDlg(CWnd* parent) : CDialog(IDD_THEMEDLG, parent)
{
}

BEGIN_MESSAGE_MAP(CThemeDlg, CDialog)
    ON_WM_DRAWITEM()
    ON_CONTROL_RANGE(BN_CLICKED, IDC_SWATCH_WINDOW, IDC_SWATCH_SELECTION, OnSwatch)
    ON_CBN_SELCHANGE(IDC_THEME_PRESET, OnPreset)
    ON_BN_CLICKED(IDC_THEME_WINACCENT, OnOption)
    ON_BN_CLICKED(IDC_THEME_AUTOCOLORS, OnOption)
    ON_BN_CLICKED(IDC_THEME_NICKS, OnOption)
    ON_BN_CLICKED(IDC_THEME_PAPER, OnOption)
    ON_CBN_SELCHANGE(IDC_THEME_TITLEBAR, OnOption)
    ON_CBN_SELCHANGE(IDC_THEME_CORNERS, OnOption)
    ON_CBN_SELCHANGE(IDC_THEME_TABS, OnOption)
    ON_CBN_SELCHANGE(IDC_THEME_BUBBLES, OnOption)
    ON_BN_CLICKED(IDC_THEME_IMPORT, OnImport)
    ON_BN_CLICKED(IDC_THEME_EXPORT, OnExport)
    ON_BN_CLICKED(IDC_THEME_RESET, OnReset)
END_MESSAGE_MAP()

BOOL CThemeDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    m_original = m_settings = ui::Settings();

    CComboBox* presets = (CComboBox*) GetDlgItem(IDC_THEME_PRESET);
    presets->AddString("Match Windows");
    presets->AddString("Light");
    presets->AddString("Dark");
    for (int i = 0; i < ui::kPresetCount; ++i)
        presets->AddString(ui::kPresets[i].name);
    presets->AddString("Your own colors");

    static const char* const titleBars[] = { "Theme colors", "Accent color", "Windows default", "Mica (Windows 11)" };
    static const char* const corners[] = { "Windows default", "Rounded", "Slightly rounded", "Square" };
    static const char* const tabs[] = { "Underline", "Filled" };
    static const char* const bubbles[] = { "Classic", "Rounded", "Square", "Soft" };
    for (const char* name : titleBars) ((CComboBox*) GetDlgItem(IDC_THEME_TITLEBAR))->AddString(name);
    for (const char* name : corners) ((CComboBox*) GetDlgItem(IDC_THEME_CORNERS))->AddString(name);
    for (const char* name : tabs) ((CComboBox*) GetDlgItem(IDC_THEME_TABS))->AddString(name);
    for (const char* name : bubbles) ((CComboBox*) GetDlgItem(IDC_THEME_BUBBLES))->AddString(name);

    Load();
    return TRUE;
}

void CThemeDlg::Load()
{
    m_loading = true;
    int preset = static_cast<int>(m_settings.mode);
    if (m_settings.mode == ui::ThemeMode::Custom) {
        const int named = ui::PresetOf(m_settings);
        preset = named >= 0 ? kFirstPreset + named : kFirstPreset + ui::kPresetCount;
    }
    ((CComboBox*) GetDlgItem(IDC_THEME_PRESET))->SetCurSel(preset);
    CheckDlgButton(IDC_THEME_WINACCENT, m_settings.accent == CLR_INVALID);
    CheckDlgButton(IDC_THEME_AUTOCOLORS, m_settings.link == CLR_INVALID && m_settings.selection == CLR_INVALID);
    CheckDlgButton(IDC_THEME_NICKS, m_settings.nickColors);
    CheckDlgButton(IDC_THEME_PAPER, m_settings.paperArt);
    ((CComboBox*) GetDlgItem(IDC_THEME_TITLEBAR))->SetCurSel(static_cast<int>(m_settings.titleBar));
    ((CComboBox*) GetDlgItem(IDC_THEME_CORNERS))->SetCurSel(static_cast<int>(m_settings.corners));
    ((CComboBox*) GetDlgItem(IDC_THEME_TABS))->SetCurSel(static_cast<int>(m_settings.tabs));
    ((CComboBox*) GetDlgItem(IDC_THEME_BUBBLES))->SetCurSel(static_cast<int>(m_settings.bubbles));
    for (UINT id = IDC_SWATCH_WINDOW; id <= IDC_SWATCH_SELECTION; ++id)
        GetDlgItem(id)->Invalidate();
    m_loading = false;
}

void CThemeDlg::Apply()
{
    ui::ApplyTheme(m_settings);
    m_settings = ui::Settings();
    Load();
}

// What each swatch shows: the colour in use, whichever way it was chosen.
COLORREF CThemeDlg::SwatchColor(UINT id) const
{
    const ui::Colors colors = ui::CurrentColors();
    switch (id) {
    case IDC_SWATCH_WINDOW:     return colors.window;
    case IDC_SWATCH_FACE:       return colors.face;
    case IDC_SWATCH_TEXT:       return colors.text;
    case IDC_SWATCH_MUTED:      return colors.muted;
    case IDC_SWATCH_BORDER:     return colors.border;
    case IDC_SWATCH_ACCENT:     return ui::Accent();
    case IDC_SWATCH_LINK:       return ui::SysColor(COLOR_HOTLIGHT);
    case IDC_SWATCH_SELECTION:  return ui::Highlight();
    }
    return RGB(0, 0, 0);
}

void CThemeDlg::OnDrawItem(int id, LPDRAWITEMSTRUCT item)
{
    if (id < IDC_SWATCH_WINDOW || id > IDC_SWATCH_SELECTION) {
        CDialog::OnDrawItem(id, item);
        return;
    }
    CDC* dc = CDC::FromHandle(item->hDC);
    CRect rc(item->rcItem);
    // Whatever the dialog paints behind its controls.
    ::FillRect(item->hDC, rc, reinterpret_cast<HBRUSH>(SendMessage(WM_CTLCOLORSTATIC,
        reinterpret_cast<WPARAM>(item->hDC), reinterpret_cast<LPARAM>(item->hwndItem))));
    const int radius = MulDiv(4, GetDpiForWindow(m_hWnd), 96);
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    const COLORREF ring = focused ? ui::Highlight() : ui::Mix(ui::Shadow(), ui::FaceText(), 25);
    CPen pen(PS_SOLID, focused ? 2 : 1, ring);
    CBrush fill(SwatchColor(id));
    CPen* oldPen = dc->SelectObject(&pen);
    CBrush* oldBrush = dc->SelectObject(&fill);
    rc.DeflateRect(1, 1);
    dc->RoundRect(rc, CPoint(radius * 2, radius * 2));
    dc->SelectObject(oldPen);
    dc->SelectObject(oldBrush);
}

void CThemeDlg::OnSwatch(UINT id)
{
    CHOOSECOLOR choose = { sizeof(choose) };
    choose.hwndOwner = m_hWnd;
    choose.rgbResult = SwatchColor(id);
    choose.lpCustColors = s_customColors;
    choose.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
    if (!ChooseColor(&choose))
        return;
    const COLORREF color = choose.rgbResult & 0xFFFFFF;
    if (id <= IDC_SWATCH_BORDER) {
        // A palette colour: from here on the colours are the user's own.
        ui::Colors colors = ui::CurrentColors();
        switch (id) {
        case IDC_SWATCH_WINDOW: colors.window = color; break;
        case IDC_SWATCH_FACE:   colors.face = color; break;
        case IDC_SWATCH_TEXT:   colors.text = color; break;
        case IDC_SWATCH_MUTED:  colors.muted = color; break;
        default:                colors.border = color; break;
        }
        m_settings.mode = ui::ThemeMode::Custom;
        m_settings.custom = colors;
        m_settings.preset[0] = '\0';
    } else if (id == IDC_SWATCH_ACCENT) {
        m_settings.accent = color;
    } else if (id == IDC_SWATCH_LINK) {
        m_settings.link = color;
    } else {
        m_settings.selection = color;
    }
    Apply();
}

void CThemeDlg::OnPreset()
{
    if (m_loading) return;
    const int index = ((CComboBox*) GetDlgItem(IDC_THEME_PRESET))->GetCurSel();
    if (index < kFirstPreset) {
        m_settings.mode = static_cast<ui::ThemeMode>(index);
    } else if (index < kFirstPreset + ui::kPresetCount) {
        m_settings = ui::WithPreset(m_settings, index - kFirstPreset);
    } else if (m_settings.mode != ui::ThemeMode::Custom) {
        // Your own colors, starting from what is shown now.
        m_settings.mode = ui::ThemeMode::Custom;
        m_settings.custom = ui::CurrentColors();
        m_settings.preset[0] = '\0';
    }
    Apply();
}

void CThemeDlg::OnOption()
{
    if (m_loading) return;
    const bool windowsAccent = IsDlgButtonChecked(IDC_THEME_WINACCENT) != 0;
    if (windowsAccent != (m_settings.accent == CLR_INVALID))
        m_settings.accent = windowsAccent ? CLR_INVALID : ui::Accent();
    const bool automatic = IsDlgButtonChecked(IDC_THEME_AUTOCOLORS) != 0;
    if (automatic) {
        m_settings.link = m_settings.selection = CLR_INVALID;
    } else if (m_settings.link == CLR_INVALID && m_settings.selection == CLR_INVALID) {
        m_settings.link = ui::SysColor(COLOR_HOTLIGHT);
        m_settings.selection = ui::Highlight();
    }
    m_settings.nickColors = IsDlgButtonChecked(IDC_THEME_NICKS) != 0;
    m_settings.paperArt = IsDlgButtonChecked(IDC_THEME_PAPER) != 0;
    m_settings.titleBar = static_cast<ui::TitleBar>(((CComboBox*) GetDlgItem(IDC_THEME_TITLEBAR))->GetCurSel());
    m_settings.corners = static_cast<ui::Corners>(((CComboBox*) GetDlgItem(IDC_THEME_CORNERS))->GetCurSel());
    m_settings.tabs = static_cast<ui::TabStyle>(((CComboBox*) GetDlgItem(IDC_THEME_TABS))->GetCurSel());
    m_settings.bubbles = static_cast<ui::BubbleStyle>(((CComboBox*) GetDlgItem(IDC_THEME_BUBBLES))->GetCurSel());
    Apply();
}

void CThemeDlg::OnImport()
{
    CFileDialog open(TRUE, "cctheme", NULL, OFN_FILEMUSTEXIST | OFN_HIDEREADONLY, kThemeFilter, this);
    if (open.DoModal() != IDOK)
        return;
    ui::ThemeSettings imported = m_settings;
    if (!ui::ImportTheme(open.GetPathName(), imported)) {
        AfxMessageBox("That file is not a Chat theme.", MB_ICONEXCLAMATION);
        return;
    }
    m_settings = imported;
    Apply();
}

void CThemeDlg::OnExport()
{
    CString name = m_settings.mode == ui::ThemeMode::Custom && m_settings.preset[0] ? m_settings.preset : "My theme";
    CFileDialog save(FALSE, "cctheme", name, OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY, kThemeFilter, this);
    if (save.DoModal() != IDOK)
        return;
    if (!ui::ExportTheme(save.GetPathName(), m_settings))
        AfxMessageBox("The theme could not be saved there.", MB_ICONEXCLAMATION);
}

void CThemeDlg::OnReset()
{
    m_settings = ui::ThemeSettings();
    Apply();
}

void CThemeDlg::OnCancel()
{
    if (memcmp(&m_original, &ui::Settings(), sizeof(m_original)) != 0)
        ui::ApplyTheme(m_original);
    CDialog::OnCancel();
}
