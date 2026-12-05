#include <sdk.h>

#include "settings_panel.h"

#include "ctx_log.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/filedlg.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <configmanager.h>
#include <manager.h>

ContextSettingsPanel::ContextSettingsPanel(wxWindow* parent, std::function<void()> onApply)
    : cbConfigurationPanel(), m_onApply(std::move(onApply))
{
    // cbConfigurationPanel's default ctor does NOT create the wxWindow; without
    // this the children have no real parent, the dialog's best size is garbage
    // and the Environment settings dialog balloons and cannot be resized.
    Create(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL);

    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));

    wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

    m_enable = new wxCheckBox(this, wxID_ANY, _("&Enable \"Context\" tab"));
    m_enable->SetValue(cfg->ReadBool(_T("/enabled"), true));

    sizer->Add(m_enable, 0, wxALL, 6);

    // two-column grid so labels and editors line up
    wxFlexGridSizer* grid = new wxFlexGridSizer(0, 2, 6, 6);
    grid->AddGrowableCol(1);

    // clangd path
    wxBoxSizer* row1 = new wxBoxSizer(wxHORIZONTAL);
    m_clangdPath = new wxTextCtrl(this, wxID_ANY, cfg->Read(_T("/clangd_path"), _T("clangd")));
    wxButton* browse = new wxButton(this, wxID_ANY, _("&Browse..."), wxDefaultPosition, wxSize(80, -1));
    row1->Add(m_clangdPath, 1, wxALIGN_CENTER_VERTICAL);
    row1->Add(browse, 0, wxLEFT, 4);
    grid->Add(new wxStaticText(this, wxID_ANY, _("clangd &path:")), 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(row1, 1, wxEXPAND);

    // display mode
    m_displayMode = new wxChoice(this, wxID_ANY);
    m_displayMode->Append(_("Complete symbol (function body / declaration)"));
    m_displayMode->Append(_("Snippet of fixed line count"));
    m_displayMode->Append(_("Whole file"));
    m_displayMode->SetSelection(static_cast<int>(ReadDisplayMode(cfg)));
    grid->Add(new wxStaticText(this, wxID_ANY, _("Show:")), 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(m_displayMode, 0, wxALIGN_CENTER_VERTICAL);

    // snippet lines (only used in snippet mode)
    m_snippetLines = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                    wxDefaultSize, wxSP_ARROW_KEYS, 5, 200,
                                    cfg->ReadInt(_T("/snippet_lines"), 30));
    grid->Add(new wxStaticText(this, wxID_ANY, _("Snippet lines:")), 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(m_snippetLines, 0, wxALIGN_CENTER_VERTICAL);

    // debounce
    m_debounceMs = new wxSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                  wxDefaultSize, wxSP_ARROW_KEYS, 0, 2000,
                                  cfg->ReadInt(_T("/debounce_ms"), 300));
    grid->Add(new wxStaticText(this, wxID_ANY, _("Debounce (ms):")), 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(m_debounceMs, 0, wxALIGN_CENTER_VERTICAL);

    sizer->Add(grid, 0, wxEXPAND | wxALL, 6);

    m_debugLog = new wxCheckBox(this, wxID_ANY, _("Write diagnostic log (%TEMP%\\cb_context_plugin.log)"));
    m_debugLog->SetValue(cfg->ReadBool(_T("/debug_log"), false));
    sizer->Add(m_debugLog, 0, wxALL, 6);

    m_followEditor = new wxCheckBox(this, wxID_ANY,
        _("&Use the editor's font and syntax highlighting colours"));
    m_followEditor->SetValue(cfg->ReadBool(_T("/follow_editor_appearance"), true));
    m_followEditor->SetToolTip(_("If unchecked, the Context pane uses a built-in light theme."));
    sizer->Add(m_followEditor, 0, wxALL, 6);

    sizer->Add(new wxStaticText(this, wxID_ANY,
        _("clangd is required (LLVM). You may enter the full path to clangd.exe,\n"
          "its folder (e.g. D:\\llvm\\bin), or just \"clangd\" to search the PATH.")),
        0, wxALL, 6);

    SetSizer(sizer);
    Fit();               // compute a sane best size from the children
    SetMinSize(GetBestSize());

    browse->Bind(wxEVT_BUTTON, &ContextSettingsPanel::OnBrowse, this);
    m_displayMode->Bind(wxEVT_CHOICE, &ContextSettingsPanel::OnDisplayModeChanged, this);
    UpdateEnabledState();
}

ContextSettingsPanel::~ContextSettingsPanel() {}

/*static*/ ContextPlugin::DisplayMode ContextSettingsPanel::ReadDisplayMode(ConfigManager* cfg)
{
    const int v = cfg->ReadInt(_T("/display_mode"), static_cast<int>(ContextPlugin::DisplayMode::CompleteSymbol));
    switch (v)
    {
        case 1: return ContextPlugin::DisplayMode::Snippet;
        case 2: return ContextPlugin::DisplayMode::WholeFile;
        default: return ContextPlugin::DisplayMode::CompleteSymbol;
    }
}

void ContextSettingsPanel::UpdateEnabledState()
{
    // the line count is meaningless unless the snippet mode is selected
    m_snippetLines->Enable(m_displayMode->GetSelection() == static_cast<int>(ContextPlugin::DisplayMode::Snippet));
}

void ContextSettingsPanel::OnDisplayModeChanged(wxCommandEvent& e)
{
    UpdateEnabledState();
    e.Skip();
}

void ContextSettingsPanel::OnBrowse(wxCommandEvent& e)
{
    wxFileDialog dlg(this, _("Select clangd executable"), wxEmptyString, _T("clangd.exe"),
                     _("Executable files (*.exe)|*.exe|All files (*.*)|*.*"),
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK)
        m_clangdPath->SetValue(dlg.GetPath());
}

void ContextSettingsPanel::OnApply()
{
    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
    cfg->Write(_T("/enabled"), m_enable->GetValue());
    cfg->Write(_T("/clangd_path"), m_clangdPath->GetValue().Trim(true).Trim(false));
    cfg->Write(_T("/display_mode"), m_displayMode->GetSelection());
    cfg->Write(_T("/snippet_lines"), m_snippetLines->GetValue());
    cfg->Write(_T("/debounce_ms"), m_debounceMs->GetValue());
    cfg->Write(_T("/debug_log"), m_debugLog->GetValue());
    cfg->Write(_T("/follow_editor_appearance"), m_followEditor->GetValue());
    ctxlog::SetEnabled(m_debugLog->GetValue());
    // Persist immediately: CB normally defers saving to app exit, so a crash or
    // a killed process would silently lose the user's settings.
    cfg->Flush();
    if (m_onApply)
        m_onApply();
    CTXLOG(_T("Settings applied: clangd='") + m_clangdPath->GetValue() + _T("'"));
}

void ContextSettingsPanel::OnCancel()
{
    // nothing to roll back
}
