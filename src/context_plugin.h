/*
 * "Context" Code::Blocks plugin.
 * Adds a "Context" pane docked next to the editors. Clicking a symbol in
 * a C/C++ editor shows its implementation (or declaration as fallback) in
 * that pane, resolved through a dedicated clangd LSP client.
 */
#pragma once

#include <map>
#include <wx/timer.h>

#include <cbplugin.h>

class ContextPanel;
class LspClient;
class wxScintilla;

class ContextPlugin : public cbPlugin
{
    public:
        /** What the Context tab shows after a symbol has been resolved. */
        enum class DisplayMode
        {
            CompleteSymbol = 0, ///< whole function body / declaration, via documentSymbol
            Snippet = 1,        ///< fixed number of lines around the definition
            WholeFile = 2       ///< the entire file, scrolled to the definition
        };

        ContextPlugin();
        ~ContextPlugin() override;

        int GetConfigurationGroup() const override { return cgEditor; }
        cbConfigurationPanel* GetConfigurationPanel(wxWindow* parent) override;
        void OnAttach() override;
        void OnRelease(bool appShutDown) override;

    private:
        // SDK events
        void OnAppStartupDone(CodeBlocksEvent& e);
        void OnEditorOpen(CodeBlocksEvent& e);
        void OnEditorClose(CodeBlocksEvent& e);
        void OnEditorSave(CodeBlocksEvent& e);
        void OnProjectClosed(CodeBlocksEvent& e);

        // UI events
        void OnEditorLeftDown(wxMouseEvent& e);
        void OnDebounceTimer(wxTimerEvent& e);

        // LSP events (main thread)
        void OnLspInitialized(wxThreadEvent& e);
        void OnLspResponse(wxThreadEvent& e);
        void OnLspExited(wxThreadEvent& e);

        // internals
        void CreatePanel();               ///< create and dock the Context pane
        void OnEditorBind(EditorBase* eb);
        void FireQuery();
        void EnsureLspForProject(cbProject* project);
        void SendDidOpen(wxScintilla* ctrl, const wxString& file);
        void SendDidOpenText(const wxString& file, const wxString& text);
        void EnsureFileOpenInLsp(const wxString& file); ///< didOpen from editor or disk if needed
        int  RequestLocation(const wxString& method);
        void HandleLocationResult(const wxString& json, bool wasDeclaration);
        void RequestSymbolRange();
        void HandleSymbolRangeResult(const wxString& json);
        void ShowResolvedLocation();
        DisplayMode CurrentDisplayMode() const;

        ContextPanel* m_panel = nullptr;
        wxTimer m_debounceTimer;
        LspClient* m_lsp = nullptr;

        struct PendingQuery
        {
            wxString file;      // absolute path
            int line = -1;      // 0-based
            int column = 0;     // utf-8 code-unit offset
            wxString symbol;
            cbEditor* editor = nullptr;
        };
        PendingQuery m_pending;

        struct ActiveQuery
        {
            wxString symbol;
            wxString uri;
            wxString method; // "textDocument/definition" | "textDocument/declaration"

            // resolved location (set once definition/declaration answered)
            wxString targetUri;
            int targetLine0 = -1;
            bool resolved = false;

            // symbol extent in the target file (complete-symbol mode); -1 = unknown
            int symbolStartLine0 = -1;
            int symbolEndLine0 = -1;     // inclusive
        };
        ActiveQuery m_active;

        std::map<wxScintilla*, cbEditor*> m_ctrlToEditor; // scintilla -> editor
        std::map<wxString, int> m_openVersions;           // file -> LSP didOpen version
};
