/*
 * The "Context" pane: an independent AUI pane docked next to the editors
 * (managed by the main frame through cbEVT_ADD_DOCK_WINDOW).
 * Top line: symbol + file:line summary. Below: read-only syntax-highlighted
 * source (complete symbol, snippet or whole file depending on the settings);
 * double-clicking it jumps to the corresponding line in the original file.
 */
#pragma once

#include <wx/panel.h>
#include <wx/string.h>

class cbStyledTextCtrl;
class wxButton;
class wxStaticText;

class ContextPanel : public wxPanel
{
    public:
        explicit ContextPanel(wxWindow* parent);

        void ShowResult(const wxString& symbol, const wxString& filePath, int line0based,
                        const wxString& kindLabel, const wxString& snippet,
                        int snippetStartLine0based);
        void ShowMessage(const wxString& msg);
        void RefreshStyles();               ///< re-apply font/colours after the settings changed

    private:
        void OnSnippetDClick(wxMouseEvent& e);
        void OnOpenFile(wxCommandEvent& e);
        static bool FollowEditorAppearance();
        void ApplyCppStyles();
        void FillLineNumberMargin();   ///< write the original line numbers into margin 0
        void UpdateLineNumberMargin(); ///< width/visibility like the main editor's
        void EnsureVisible();           // ask the main frame to show the pane
        int SnippetToOriginalLine(int snippetLine) const;

        wxStaticText* m_info = nullptr;
        cbStyledTextCtrl* m_code = nullptr;
        wxButton* m_openBtn = nullptr;

        wxString m_symbol;
        wxString m_file;
        int m_line0 = -1;
        int m_snippetStartLine0 = -1;
};
