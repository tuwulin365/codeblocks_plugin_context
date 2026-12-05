/*
 * Plugin settings page (appears under Settings -> Editor -> Context).
 */
#pragma once

#include "context_plugin.h"
#include "configurationpanel.h"

#include <functional>

class wxCheckBox;
class wxChoice;
class wxSpinCtrl;
class wxTextCtrl;
class wxButton;
class ConfigManager;

class ContextSettingsPanel : public cbConfigurationPanel
{
    public:
        /** onApply, if given, runs after the settings have been written (e.g. to refresh the pane). */
        explicit ContextSettingsPanel(wxWindow* parent, std::function<void()> onApply = {});
        ~ContextSettingsPanel() override;

        wxString GetTitle() const override { return _("Context"); }
        wxString GetBitmapBaseName() const override { return _T("generic-plugin"); }
        void OnApply() override;
        void OnCancel() override;

        /** Read /display_mode from config, mapping unknown values to the default. */
        static ContextPlugin::DisplayMode ReadDisplayMode(ConfigManager* cfg);

    private:
        void OnBrowse(wxCommandEvent& e);
        void OnDisplayModeChanged(wxCommandEvent& e);
        void UpdateEnabledState();

        wxCheckBox* m_enable = nullptr;
        wxTextCtrl* m_clangdPath = nullptr;
        wxChoice* m_displayMode = nullptr;
        wxSpinCtrl* m_snippetLines = nullptr;
        wxSpinCtrl* m_debounceMs = nullptr;
        wxCheckBox* m_debugLog = nullptr;
        wxCheckBox* m_followEditor = nullptr;
        std::function<void()> m_onApply;
};
