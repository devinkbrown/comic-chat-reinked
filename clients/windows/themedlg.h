// themedlg.h: View > Theme > Customize. Every change is shown at once;
// Cancel puts back the theme the dialog opened with.
#pragma once

class CThemeDlg : public CDialog
{
public:
    CThemeDlg(CWnd* parent = NULL);

protected:
    ui::ThemeSettings m_original, m_settings;
    bool m_loading = false;

    void Apply();           // the settings become the look
    void Load();            // the controls show the settings
    COLORREF SwatchColor(UINT id) const;

    virtual BOOL OnInitDialog();
    virtual void OnCancel();
    afx_msg void OnDrawItem(int id, LPDRAWITEMSTRUCT item);
    afx_msg void OnSwatch(UINT id);
    afx_msg void OnPreset();
    afx_msg void OnOption();
    afx_msg void OnImport();
    afx_msg void OnExport();
    afx_msg void OnReset();
    DECLARE_MESSAGE_MAP()
};
