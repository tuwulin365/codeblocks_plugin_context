#include <sdk.h>

#include "context_plugin.h"

#include <wx/filename.h>
#include <wx/tokenzr.h>

#include <cbeditor.h>
#include <cbproject.h>
#include <cbstyledtextctrl.h>
#include <configmanager.h>
#include <configurationpanel.h>
#include <editormanager.h>
#include <encodingdetector.h>
#include <globals.h>
#include <manager.h>
#include <sdk_events.h>

#include <wx/aui/auibook.h>
#include <wx/wxscintilla.h>

#include "compile_commands.h"
#include "context_panel.h"
#include "ctx_log.h"
#include "json_utils.h"
#include "lsp_client.h"
#include "settings_panel.h"

// ---------------------------------------------------------------- ctor/dtor

ContextPlugin::ContextPlugin()
{
    ctxlog::Init();
    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
    ctxlog::SetEnabled(cfg->ReadBool(_T("/debug_log"), false) || ctxlog::IsEnabled());

    m_debounceTimer.SetOwner(this, wxID_HIGHEST + 1);

    Bind(wxEVT_TIMER, &ContextPlugin::OnDebounceTimer, this,
         m_debounceTimer.GetId());
    Bind(LSP_EVT_RESPONSE, &ContextPlugin::OnLspResponse, this);
    Bind(LSP_EVT_INITIALIZED, &ContextPlugin::OnLspInitialized, this);
    Bind(LSP_EVT_EXITED, &ContextPlugin::OnLspExited, this);
}

ContextPlugin::~ContextPlugin()
{
}

// ---------------------------------------------------------------- attach/release

void ContextPlugin::OnAttach()
{
    CTXLOG(_T("OnAttach: begin"));

    // Dock the pane right away: during start-up the main frame loads its saved
    // perspective *after* plugins attach (MainFrame ctor: ScanForPlugins() then
    // LoadWindowState()), and wxAuiManager::LoadPerspective() restores every pane
    // that already exists -- including its saved dock size. A pane added only after
    // the perspective was loaded would be laid out from its desiredSize instead,
    // because LoadPerspective() drops the dock_size of panes it cannot find.
    // The first run (nothing saved yet) leaves the pane hidden; cbEVT_APP_STARTUP_DONE
    // shows it then.
    CreatePanel();

    if (!Manager::IsAppStartedUp())
        Manager::Get()->RegisterEventSink(
            cbEVT_APP_STARTUP_DONE,
            new cbEventFunctor<ContextPlugin, CodeBlocksEvent>(this, &ContextPlugin::OnAppStartupDone));

    // SDK events (functor ownership is taken by Manager; cleaned up on release)
    Manager::Get()->RegisterEventSink(
        cbEVT_EDITOR_OPEN,
        new cbEventFunctor<ContextPlugin, CodeBlocksEvent>(this, &ContextPlugin::OnEditorOpen));
    Manager::Get()->RegisterEventSink(
        cbEVT_EDITOR_CLOSE,
        new cbEventFunctor<ContextPlugin, CodeBlocksEvent>(this, &ContextPlugin::OnEditorClose));
    Manager::Get()->RegisterEventSink(
        cbEVT_EDITOR_SAVE,
        new cbEventFunctor<ContextPlugin, CodeBlocksEvent>(this, &ContextPlugin::OnEditorSave));
    Manager::Get()->RegisterEventSink(
        cbEVT_PROJECT_CLOSE,
        new cbEventFunctor<ContextPlugin, CodeBlocksEvent>(this, &ContextPlugin::OnProjectClosed));

    // bind mouse clicks for editors that already exist (plugin can be attached late)
    EditorManager* em = Manager::Get()->GetEditorManager();
    for (int i = 0; i < em->GetEditorsCount(); ++i)
        OnEditorBind(em->GetEditor(i));
    CTXLOG(wxString::Format(_T("OnAttach: done, %d editor(s) already open"), em->GetEditorsCount()));
    {
        ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
        CTXLOG(wxString::Format(_T("OnAttach: clangd_path='%s' enabled=%d"),
                                cfg->Read(_T("/clangd_path"), _T("<unset>")),
                                cfg->ReadBool(_T("/enabled"), true) ? 1 : 0));
    }
}

void ContextPlugin::OnRelease(bool appShutDown)
{
    CTXLOG(wxString::Format(_T("OnRelease: appShutDown=%d, %u bound editors"),
                            appShutDown ? 1 : 0, static_cast<unsigned>(m_ctrlToEditor.size())));
    m_debounceTimer.Stop();

    // On shutdown every editor has already been destroyed by the main frame, so the
    // controls in m_ctrlToEditor are dangling pointers: never touch them. Unbinding is
    // unnecessary anyway because the handlers die with the windows.
    if (!appShutDown)
    {
        for (auto& kv : m_ctrlToEditor)
            kv.first->Unbind(wxEVT_LEFT_DOWN, &ContextPlugin::OnEditorLeftDown, this);
    }
    m_ctrlToEditor.clear();

    if (m_lsp)
    {
        delete m_lsp;
        m_lsp = nullptr;
    }

    if (m_panel)
    {
        // On application shutdown MainFrame has already uninitialised its AUI manager
        // and Manager::ProcessEvent() drops every event, so the pane must not be
        // detached (and must not be destroyed while still owned by the frame):
        // the frame destroys its children itself.
        if (!appShutDown)
        {
            // detach the pane from the main frame's AUI manager first; the dock API does not
            // take ownership of the window, so we destroy it ourselves afterwards
            CodeBlocksDockEvent evtRemove(cbEVT_REMOVE_DOCK_WINDOW);
            evtRemove.pWindow = m_panel;
            Manager::Get()->ProcessEvent(evtRemove);
            m_panel->Destroy();
        }
        m_panel = nullptr;
    }
}

void ContextPlugin::OnAppStartupDone(CodeBlocksEvent& /*e*/)
{
    // The perspective has been loaded by now. If it contained ContextPane it was
    // restored (size, position, visibility) and there is nothing to do. Otherwise
    // (first run, or the user removed the pane from the layout) LoadPerspective()
    // left it hidden -- show it now.
    if (!m_panel)
        return;
    wxAuiManager* mgr = wxAuiManager::GetManager(Manager::Get()->GetAppWindow());
    if (!mgr)
        return;
    wxAuiPaneInfo& pane = mgr->GetPane(m_panel);
    if (pane.IsOk() && !pane.IsShown())
    {
        pane.Show();
        mgr->Update();
        CTXLOG(_T("OnAppStartupDone: ContextPane was not in the saved layout, shown"));
    }
    else
        CTXLOG(_T("OnAppStartupDone: ContextPane restored from the saved layout"));
}

void ContextPlugin::CreatePanel()
{
    if (m_panel)
        return;

    m_panel = new ContextPanel(Manager::Get()->GetAppWindow());

    // Dock the panel as an independent AUI pane on the right of the editors. The main
    // frame manages it like its own panes: the user can drag/float/hide it and the
    // layout is saved with the rest of the perspective.
    CodeBlocksDockEvent evtDock(cbEVT_ADD_DOCK_WINDOW);
    evtDock.pWindow     = m_panel;
    evtDock.name        = _T("ContextPane");
    evtDock.title       = _("Context");
    evtDock.dockSide    = CodeBlocksDockEvent::dsRight;
    evtDock.shown       = true;
    evtDock.hideable    = true;
    evtDock.desiredSize = wxSize(520, 400);
    evtDock.minimumSize = wxSize(220, 160);
    Manager::Get()->ProcessEvent(evtDock);
    CTXLOG(_T("CreatePanel: docked ContextPane"));
}

cbConfigurationPanel* ContextPlugin::GetConfigurationPanel(wxWindow* parent)
{
    // Let the page refresh the pane immediately when the appearance option changes.
    return new ContextSettingsPanel(parent, [this]() { if (m_panel) m_panel->RefreshStyles(); });
}

// ---------------------------------------------------------------- editor events

void ContextPlugin::OnEditorBind(EditorBase* eb)
{
    cbEditor* ed = dynamic_cast<cbEditor*>(eb);
    if (!ed || !ed->GetControl())
    {
        CTXLOG(_T("OnEditorBind: not a cbEditor or no control, skipped"));
        return;
    }
    wxScintilla* sc = ed->GetControl();
    if (m_ctrlToEditor.find(sc) != m_ctrlToEditor.end())
        return;
    // only C/C++ files
    const wxString ext = wxFileName(ed->GetFilename()).GetExt().Lower();
    if (ext != _T("c") && ext != _T("cpp") && ext != _T("cc") && ext != _T("cxx") &&
        ext != _T("h") && ext != _T("hpp") && ext != _T("hh") && ext != _T("hxx") &&
        ext != _T("inl") && ext != _T("ipp"))
    {
        CTXLOG(_T("OnEditorBind: non-C/C++ file, skipped: ") + ed->GetFilename());
        return;
    }
    m_ctrlToEditor[sc] = ed;
    sc->Bind(wxEVT_LEFT_DOWN, &ContextPlugin::OnEditorLeftDown, this);
    CTXLOG(_T("OnEditorBind: bound ") + ed->GetFilename());
}

void ContextPlugin::OnEditorOpen(CodeBlocksEvent& e)
{
    // Editors opened while the workspace loads arrive before the panel exists;
    // binding the mouse handler does not depend on the panel, so never skip here.
    EditorBase* eb = e.GetEditor();
    CTXLOG(_T("OnEditorOpen: ") + (eb ? eb->GetFilename() : wxString(_T("(null)"))));
    OnEditorBind(eb);
    e.Skip();
}

void ContextPlugin::OnEditorClose(CodeBlocksEvent& e)
{
    EditorBase* eb = e.GetEditor();
    if (eb)
    {
        wxScintilla* sc = dynamic_cast<cbEditor*>(eb) ? dynamic_cast<cbEditor*>(eb)->GetControl()
                                                      : nullptr;
        if (sc)
        {
            auto it = m_ctrlToEditor.find(sc);
            if (it != m_ctrlToEditor.end())
            {
                it->first->Unbind(wxEVT_LEFT_DOWN, &ContextPlugin::OnEditorLeftDown, this);
                m_ctrlToEditor.erase(it);
            }
            m_openVersions.erase(eb->GetFilename());
        }
    }
    e.Skip();
}

void ContextPlugin::OnEditorSave(CodeBlocksEvent& e)
{
    EditorBase* eb = e.GetEditor();
    if (!eb || !m_lsp || !m_lsp->IsRunning())
        return;
    const wxString file = eb->GetFilename();
    auto it = m_openVersions.find(file);
    if (it == m_openVersions.end())
        return;
    const int version = ++it->second;

    cbjx::Value params = cbjx::Value::MakeObject();
    cbjx::Value td = cbjx::Value::MakeObject();
    td.Add(_T("uri"), cbjx::Value::MakeString(lsp::FileUri(file)));
    td.Add(_T("version"), cbjx::Value::MakeNumber(version));
    params.Add(_T("textDocument"), td);
    cbjx::Value changes = cbjx::Value::MakeArray();
    cbjx::Value change = cbjx::Value::MakeObject();
    cbEditor* ed = dynamic_cast<cbEditor*>(eb);
    change.Add(_T("text"), cbjx::Value::MakeString(ed && ed->GetControl()
                                  ? ed->GetControl()->GetText()
                                  : wxString()));
    changes.Push(change);
    params.Add(_T("contentChanges"), changes);
    m_lsp->SendNotification(_T("textDocument/didChange"), params.Serialize());
    e.Skip();
}

void ContextPlugin::OnProjectClosed(CodeBlocksEvent& e)
{
    // Don't tear the clangd process down from inside the project-closing event:
    // stopping it is asynchronous (wxProcess::OnTerminate is queued) and doing it
    // here, while the main frame is closing the workspace, corrupts the heap at
    // shutdown. The client is stopped in OnRelease, or restarted for the next
    // project by EnsureLspForProject (root dir differs -> Start() -> Stop()).
    e.Skip();
}

// ---------------------------------------------------------------- click handling

void ContextPlugin::OnEditorLeftDown(wxMouseEvent& e)
{
    wxScintilla* sc = dynamic_cast<wxScintilla*>(e.GetEventObject());
    auto it = sc ? m_ctrlToEditor.find(sc) : m_ctrlToEditor.end();
    if (!sc || it == m_ctrlToEditor.end() || !m_panel)
    {
        e.Skip();
        return;
    }

    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
    if (!cfg->ReadBool(_T("/enabled"), true))
    {
        CTXLOG(_T("OnEditorLeftDown: plugin disabled in settings, ignored"));
        e.Skip();
        return;
    }

    const int pos = sc->PositionFromPointClose(e.GetX(), e.GetY());
    if (pos < 0)
    {
        e.Skip();
        return;
    }
    const int line = sc->LineFromPosition(pos);
    if (line < 0)
    {
        e.Skip();
        return;
    }
    const int charOffset = pos - sc->PositionFromLine(line);
    const int wordStart = sc->WordStartPosition(pos, true);
    const int wordEnd = sc->WordEndPosition(pos, true);
    if (wordEnd <= wordStart)
    {
        CTXLOG(wxString::Format(_T("OnEditorLeftDown: no word at (%d,%d)"), e.GetX(), e.GetY()));
        e.Skip();
        return;
    }

    m_pending.file = it->second->GetFilename();
    m_pending.line = line;
    m_pending.column = charOffset;
    m_pending.symbol = sc->GetTextRange(wordStart, wordEnd);
    m_pending.editor = it->second;

    CTXLOG(wxString::Format(_T("OnEditorLeftDown: symbol '%s' %s:%d:%d"),
                            m_pending.symbol, wxFileName(m_pending.file).GetFullName(),
                            line + 1, charOffset));
    m_debounceTimer.StartOnce(cfg->ReadInt(_T("/debounce_ms"), 300));
    e.Skip(); // never consume the click
}

void ContextPlugin::OnDebounceTimer(wxTimerEvent& e)
{
    CTXLOG(_T("OnDebounceTimer: firing query"));
    FireQuery();
}

// ---------------------------------------------------------------- querying

void ContextPlugin::FireQuery()
{
    if (!m_panel || m_pending.file.empty() || !m_pending.editor)
    {
        CTXLOG(_T("FireQuery: nothing pending"));
        return;
    }

    const wxString file = m_pending.file;
    ProjectFile* pf = m_pending.editor->GetProjectFile();
    cbProject* prj = pf ? pf->GetParentProject() : nullptr;
    if (!prj)
    {
        CTXLOG(_T("FireQuery: file is not part of a project: ") + file);
        m_panel->ShowMessage(wxString::Format(
            _("\"%s\" does not belong to a Code::Blocks project;\n"
              "only symbols in project files are resolved."),
            wxFileName(file).GetFullName()));
        return;
    }

    CTXLOG(_T("FireQuery: project=") + prj->GetBasePath());
    EnsureLspForProject(prj);
    if (!m_lsp || !m_lsp->IsRunning())
    {
        CTXLOG(_T("FireQuery: clangd not running, abort"));
        return; // error already shown
    }
    CTXLOG(wxString::Format(_T("FireQuery: clangd running (initialized=%d)"),
                            m_lsp->IsInitialized() ? 1 : 0));

    // make sure clangd knows this document
    if (m_openVersions.find(file) == m_openVersions.end())
        SendDidOpen(m_pending.editor->GetControl(), file);
    // clangd replies asynchronously
    m_active = ActiveQuery();
    m_active.symbol = m_pending.symbol;
    m_active.uri = lsp::FileUri(file);
    m_active.method = _T("textDocument/definition");
    m_panel->ShowMessage(wxString::Format(_("Resolving %s..."), m_active.symbol));
    const int reqId = RequestLocation(m_active.method);
    CTXLOG(wxString::Format(_T("FireQuery: sent %s request id=%d uri=%s"),
                            m_active.method, reqId, m_active.uri));
}

int ContextPlugin::RequestLocation(const wxString& method)
{
    cbjx::Value params = cbjx::Value::MakeObject();
    cbjx::Value td = cbjx::Value::MakeObject();
    td.Add(_T("uri"), cbjx::Value::MakeString(m_active.uri));
    params.Add(_T("textDocument"), td);
    cbjx::Value pos = cbjx::Value::MakeObject();
    pos.Add(_T("line"), cbjx::Value::MakeNumber(m_pending.line));
    pos.Add(_T("character"), cbjx::Value::MakeNumber(m_pending.column));
    params.Add(_T("position"), pos);
    return m_lsp->SendRequest(method, params.Serialize());
}

void ContextPlugin::SendDidOpen(wxScintilla* ctrl, const wxString& file)
{
    if (!ctrl)
        return;
    SendDidOpenText(file, ctrl->GetText());
}

void ContextPlugin::SendDidOpenText(const wxString& file, const wxString& text)
{
    const int version = ++m_openVersions[file];
    const wxString ext = wxFileName(file).GetExt().Lower();

    cbjx::Value params = cbjx::Value::MakeObject();
    cbjx::Value td = cbjx::Value::MakeObject();
    td.Add(_T("uri"), cbjx::Value::MakeString(lsp::FileUri(file)));
    td.Add(_T("languageId"),
           cbjx::Value::MakeString(ext == _T("c") ? _T("c") : _T("cpp")));
    td.Add(_T("version"), cbjx::Value::MakeNumber(version));
    td.Add(_T("text"), cbjx::Value::MakeString(text));
    params.Add(_T("textDocument"), td);
    m_lsp->SendNotification(_T("textDocument/didOpen"), params.Serialize());
}

void ContextPlugin::EnsureFileOpenInLsp(const wxString& file)
{
    // clangd only answers documentSymbol for files it has an AST for, i.e. files
    // opened through didOpen. A definition in another translation unit (not
    // open in an editor) must be opened from disk first, otherwise clangd
    // replies "trying to get AST for non-added document" and the symbol range
    // is lost.
    if (m_openVersions.find(file) != m_openVersions.end())
        return;

    // Prefer the editor's live text (unsaved changes) over the file on disk.
    cbEditor* ed = dynamic_cast<cbEditor*>(Manager::Get()->GetEditorManager()->IsOpen(file));
    if (ed && ed->GetControl())
    {
        SendDidOpen(ed->GetControl(), file);
        return;
    }

    EncodingDetector det(file, false);
    if (!det.IsOK())
    {
        CTXLOG(_T("EnsureFileOpenInLsp: cannot read ") + file);
        return;
    }
    SendDidOpenText(file, det.GetWxStr());
    CTXLOG(_T("EnsureFileOpenInLsp: opened from disk ") + file);
}

void ContextPlugin::EnsureLspForProject(cbProject* project)
{
    const wxString projectDir = project->GetBasePath();
    if (m_lsp && m_lsp->IsRunning() && m_lsp->GetRootDir() == projectDir)
        return;

    // switch projects: stop the old clangd instance
    if (m_lsp)
    {
        delete m_lsp;
        m_lsp = nullptr;
    }
    m_openVersions.clear();

    // generate compile_commands.json (best effort; clangd also probes build dirs)
    wxString genErr;
    const wxString dbPath = projectDir + wxFILE_SEP_PATH + _T("compile_commands.json");
    const bool generated = ccgen::Generate(project, dbPath, genErr);
    wxString note;
    if (!generated)
        note = _("(warning: could not generate compile_commands.json: ") + genErr + _T(")\n");
    CTXLOG(wxString::Format(_T("EnsureLsp: compile_commands %s (%s) -> %s"),
                            generated ? _T("generated") : _T("FAILED"), genErr, dbPath));

    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
    const wxString clangdPath = cfg->Read(_T("/clangd_path"), _T("clangd"));

    m_lsp = new LspClient(this);
    wxString err;
    CTXLOG(_T("EnsureLsp: starting clangd '") + clangdPath + _T("' root=") + projectDir);
    if (!m_lsp->Start(clangdPath, projectDir, err))
    {
        CTXLOG(_T("EnsureLsp: Start FAILED: ") + err);
        delete m_lsp;
        m_lsp = nullptr;
        m_panel->ShowMessage(note + err);
        return;
    }
    CTXLOG(_T("EnsureLsp: clangd started"));
}

// ---------------------------------------------------------------- LSP responses

void ContextPlugin::OnLspInitialized(wxThreadEvent& e)
{
    CTXLOG(_T("OnLspInitialized: handshake complete"));
    if (m_lsp)
        m_lsp->CompleteInitialization();
}

void ContextPlugin::OnLspExited(wxThreadEvent& e)
{
    CTXLOG(_T("OnLspExited: clangd process ended"));
    if (m_panel)
        m_panel->ShowMessage(_("clangd has exited unexpectedly."));
}

void ContextPlugin::OnLspResponse(wxThreadEvent& e)
{
    const wxString json = e.GetString();
    const int id = e.GetInt();
    const wxString method = m_lsp ? m_lsp->TakeMethodForId(id) : wxString();
    CTXLOG(wxString::Format(_T("OnLspResponse: id=%d method='%s' len=%d body=%s"),
                            id, method, (int)json.length(),
                            json.length() > 600 ? json.Left(600) + _T("...") : json));
    if (!m_panel || !m_lsp)
        return;

    // route by the method the response belongs to; ignore anything else (initialize etc.)
    if (method == _T("textDocument/documentSymbol"))
        HandleSymbolRangeResult(json);
    else if (method == _T("textDocument/definition") || method == _T("textDocument/declaration"))
        HandleLocationResult(json, method == _T("textDocument/declaration"));
}

void ContextPlugin::HandleLocationResult(const wxString& json, bool wasDeclaration)
{
    cbjx::Value root;
    if (!cbjx::Parse(json, root) || !root.IsObject())
    {
        CTXLOG(_T("HandleLocationResult: JSON parse failed"));
        m_panel->ShowMessage(_("Invalid response from clangd."));
        return;
    }

    const cbjx::Value* err = root.Find(_T("error"));
    if (err && err->IsObject())
    {
        const cbjx::Value* msg = err->Find(_T("message"));
        CTXLOG(_T("HandleLocationResult: clangd error: ") + (msg ? msg->GetString() : wxString()));
        m_panel->ShowMessage(_("clangd error: ") + (msg ? msg->GetString() : wxString()));
        return;
    }

    // extract the first location from result: Location | Location[] | LocationLink | LocationLink[]
    wxString uri;
    const cbjx::Value* rangeVal = nullptr;
    const cbjx::Value* result = root.Find(_T("result"));
    const cbjx::Value* loc = nullptr;
    if (result && result->IsObject())
        loc = result;
    else if (result && result->IsArray() && !result->arr.empty() && result->arr[0].IsObject())
        loc = &result->arr[0];

    if (loc)
    {
        // Location: {uri, range}     LocationLink: {targetUri, targetRange, targetSelectionRange}
        const cbjx::Value* uriVal = loc->Find(_T("uri"));
        const cbjx::Value* targetUriVal = loc->Find(_T("targetUri"));
        if (uriVal && uriVal->IsString())
        {
            uri = uriVal->GetString();
            rangeVal = loc->Find(_T("range"));
        }
        else if (targetUriVal && targetUriVal->IsString())
        {
            uri = targetUriVal->GetString();
            rangeVal = loc->Find(_T("targetSelectionRange"));
            if (!rangeVal)
                rangeVal = loc->Find(_T("targetRange"));
        }
    }

    if (uri.empty() || !rangeVal || !rangeVal->IsObject())
    {
        CTXLOG(wxString::Format(_T("HandleLocationResult: no location for '%s' (wasDeclaration=%d)"),
                                m_active.symbol, wasDeclaration ? 1 : 0));
        if (!wasDeclaration)
        {
            // fallback: try the declaration
            m_active.method = _T("textDocument/declaration");
            RequestLocation(m_active.method);
        }
        else
            m_panel->ShowMessage(wxString::Format(_("No implementation or declaration found: %s"),
                                                  m_active.symbol));
        return;
    }

    const cbjx::Value* startVal = rangeVal->Find(_T("start"));
    if (!startVal || !startVal->IsObject())
    {
        m_panel->ShowMessage(_("Unsupported range format from clangd."));
        return;
    }
    const cbjx::Value* lineVal = startVal->Find(_T("line"));
    const int line0 = lineVal ? static_cast<int>(lineVal->GetNumber(0)) : 0;

    m_active.targetUri = uri;
    m_active.targetLine0 = line0;
    m_active.resolved = true;

    // In "complete symbol" mode ask clangd for the extent of the symbol at the
    // location; every other mode can render straight away.
    if (CurrentDisplayMode() == DisplayMode::CompleteSymbol)
    {
        RequestSymbolRange();
        return;
    }
    ShowResolvedLocation();
}

ContextPlugin::DisplayMode ContextPlugin::CurrentDisplayMode() const
{
    ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
    return ContextSettingsPanel::ReadDisplayMode(cfg);
}

void ContextPlugin::RequestSymbolRange()
{
    if (!m_lsp)
        return;
    // the definition is often in another file than the one being edited
    EnsureFileOpenInLsp(lsp::UriToPath(m_active.targetUri));
    cbjx::Value params = cbjx::Value::MakeObject();
    cbjx::Value td = cbjx::Value::MakeObject();
    td.Add(_T("uri"), cbjx::Value::MakeString(m_active.targetUri));
    params.Add(_T("textDocument"), td);
    m_lsp->SendRequest(_T("textDocument/documentSymbol"), params.Serialize());
}

namespace
{
// Position comparison on a hierarchical DocumentSymbol tree; both clangd and the
// plugin use utf-8 position encoding, but only the line matters for containment
// of a whole-line range, so comparing lines first keeps this encoding-agnostic.
bool PositionLess(int line, int character, int refLine, int refCharacter)
{
    return line < refLine || (line == refLine && character < refCharacter);
}

/** Find the innermost symbol whose range contains (line, character), searching children first. */
const cbjx::Value* FindSymbolAt(const cbjx::Value& node, int line, int character)
{
    const cbjx::Value* children = node.Find(_T("children"));
    if (children && children->IsArray())
        for (const cbjx::Value& child : children->arr)
        {
            const cbjx::Value* hit = FindSymbolAt(child, line, character);
            if (hit)
                return hit;
        }

    const cbjx::Value* range = node.Find(_T("range"));
    const cbjx::Value* start = range ? range->Find(_T("start")) : nullptr;
    const cbjx::Value* end = range ? range->Find(_T("end")) : nullptr;
    if (!start || !end)
        return nullptr;
    const cbjx::Value* sl = start->Find(_T("line"));
    const cbjx::Value* sc = start->Find(_T("character"));
    const cbjx::Value* el = end->Find(_T("line"));
    const cbjx::Value* ec = end->Find(_T("character"));
    if (!sl || !sc || !el || !ec)
        return nullptr;

    const int sl0 = static_cast<int>(sl->GetNumber(-1));
    const int sc0 = static_cast<int>(sc->GetNumber(0));
    const int el0 = static_cast<int>(el->GetNumber(-1));
    const int ec0 = static_cast<int>(ec->GetNumber(0));
    if (sl0 < 0 || el0 < 0)
        return nullptr;

    // containment: start <= pos <= end (inclusive end so the cursor may sit on the closing brace)
    const bool afterStart = !PositionLess(line, character, sl0, sc0);
    const bool beforeEnd = !PositionLess(el0, ec0, line, character);
    return (afterStart && beforeEnd) ? &node : nullptr;
}
} // namespace

void ContextPlugin::HandleSymbolRangeResult(const wxString& json)
{
    if (!m_active.resolved)
        return; // stale response

    cbjx::Value root;
    const cbjx::Value* result = nullptr;
    if (cbjx::Parse(json, root) && root.IsObject())
        result = root.Find(_T("result"));
    if (result && result->IsArray())
    {
        // the location points at the symbol name; use its line and a column of 0 so the
        // search also matches symbols whose range starts at column 0 on that line
        const cbjx::Value* best = nullptr;
        for (const cbjx::Value& top : result->arr)
        {
            const cbjx::Value* hit = FindSymbolAt(top, m_active.targetLine0, 0);
            if (hit)
                best = hit;
        }
        if (best)
        {
            const cbjx::Value* range = best->Find(_T("range"));
            const cbjx::Value* end = range ? range->Find(_T("end")) : nullptr;
            const cbjx::Value* el = end ? end->Find(_T("line")) : nullptr;
            if (el)
            {
                m_active.symbolStartLine0 = m_active.targetLine0;
                m_active.symbolEndLine0 = static_cast<int>(el->GetNumber(m_active.targetLine0));
            }
        }
    }
    ShowResolvedLocation();
}

void ContextPlugin::ShowResolvedLocation()
{
    const wxString uri = m_active.targetUri;
    const int line0 = m_active.targetLine0;

    // read the target file
    const wxString path = lsp::UriToPath(uri);
    EncodingDetector det(path, false);
    if (!det.IsOK())
    {
        CTXLOG(_T("ShowResolvedLocation: cannot read ") + path);
        m_panel->ShowMessage(wxString::Format(_("Cannot read %s"), path));
        return;
    }
    const wxString content = det.GetWxStr();
    wxArrayString lines;
    wxString cur;
    for (size_t i = 0; i < content.length(); ++i)
    {
        const wxChar c = content[i];
        if (c == _T('\n'))
        {
            if (!cur.empty() && cur.Last() == _T('\r'))
                cur.RemoveLast();
            lines.push_back(cur);
            cur.clear();
        }
        else
            cur << c;
    }
    if (!cur.empty())
        lines.push_back(cur);

    const int total = static_cast<int>(lines.size());
    const DisplayMode mode = CurrentDisplayMode();
    const bool wasDeclaration = m_active.method == _T("textDocument/declaration");

    int start = 0;
    int end = total; // exclusive
    wxString modeLabel;
    if (mode == DisplayMode::WholeFile)
    {
        modeLabel = _("whole file");
    }
    else if (mode == DisplayMode::Snippet)
    {
        ConfigManager* cfg = Manager::Get()->GetConfigManager(_T("context_plugin"));
        const int maxLines = cfg->ReadInt(_T("/snippet_lines"), 30);
        const int contextBefore = 3;
        start = wxMax(0, line0 - contextBefore);
        if (line0 + 1 > start + maxLines)
            start = wxMax(0, line0 + 1 - maxLines);
        end = wxMin(total, start + maxLines);
        modeLabel = _("snippet");
    }
    else // CompleteSymbol
    {
        if (m_active.symbolStartLine0 >= 0 && m_active.symbolEndLine0 >= m_active.symbolStartLine0)
        {
            start = wxMax(0, m_active.symbolStartLine0);
            end = wxMin(total, m_active.symbolEndLine0 + 1);
            modeLabel = _("complete symbol");
        }
        else
        {
            // clangd did not report a containing symbol (e.g. a macro or a global
            // variable without a range): fall back to a small window around the line.
            start = wxMax(0, line0 - 3);
            end = wxMin(total, start + 8);
            modeLabel = _("complete symbol (no range reported)");
        }
    }

    wxString snippet;
    for (int i = start; i < end; ++i)
    {
        snippet << lines[i];
        if (i + 1 < end)
            snippet << _T('\n');
    }

    CTXLOG(wxString::Format(_T("ShowResolvedLocation: '%s' at %s:%d (%s, %s), lines %d-%d of %d"),
                            m_active.symbol, path, line0 + 1,
                            wasDeclaration ? "declaration" : "implementation",
                            modeLabel.mb_str(), start + 1, end, total));
    m_panel->ShowResult(m_active.symbol, path, line0,
                        wasDeclaration ? _("declaration") : _("implementation"),
                        snippet, start);
}

// ---------------------------------------------------------------- registration

namespace
{
PluginRegistrant<ContextPlugin> thePluginRegistrant(_T("ContextPlugin"));
}
