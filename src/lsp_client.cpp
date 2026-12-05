#include "lsp_client.h"
#include "ctx_log.h"

#include <wx/filename.h>
#include <wx/filefn.h>
#include <cstdio>
#include <wx/log.h>
#include <wx/utils.h>

wxDEFINE_EVENT(LSP_EVT_RESPONSE, wxThreadEvent);
wxDEFINE_EVENT(LSP_EVT_INITIALIZED, wxThreadEvent);
wxDEFINE_EVENT(LSP_EVT_EXITED, wxThreadEvent);

// ---------------------------------------------------------------- uri helpers

namespace lsp
{
wxString ResolveClangdExecutable(const wxString& setting, wxString& errMsg)
{
    wxString s = setting;
    s.Trim(true).Trim(false);

    if (s.empty())
    {
        errMsg = _("No clangd path configured.\n"
                   "Set it in Settings -> Editor -> Context (e.g. \"D:\\llvm\\bin\\clangd.exe\").");
        return wxEmptyString;
    }

    // bare name (no path separators at all): let PATH decide, but verify it exists
    if (s.find(wxFILE_SEP_PATH) == wxString::npos && s.find('/') == wxString::npos)
    {
        const wxString pathEnv = wxGetenv(_T("PATH"));
        wxString found;
        if (wxFindFileInPath(&found, pathEnv, s.EndsWith(_T(".exe")) ? s : s + _T(".exe")))
            return wxFileName(found).GetFullPath();

        errMsg = wxString::Format(_("\"%s\" was not found in PATH.\n"
                                    "Enter the full path to clangd.exe in plugin settings."),
                                  s);
        return wxEmptyString;
    }

    wxFileName fn(s);
    if (fn.IsDir())
    {
        // user pointed at the bin folder: pick clangd.exe inside it
        fn.SetFullName(_T("clangd.exe"));
    }
    else if (fn.GetExt().empty())
    {
        fn.SetExt(_T("exe"));
    }

    if (!wxFileName::FileExists(fn.GetFullPath()))
    {
        errMsg = wxString::Format(_("clangd not found at \"%s\".\n"
                                    "Check the path in Settings -> Editor -> Context."),
                                  fn.GetFullPath());
        return wxEmptyString;
    }
    return fn.GetFullPath();
}

wxString FileUri(const wxString& path)
{
    wxString p = path;
    p.Replace(_T("\\"), _T("/"));
    // "D:/foo/bar.cpp" -> "file:///D:/foo/bar.cpp"
    if (p.length() > 1 && p[1] == _T(':'))
        return _T("file:///") + p;
    return _T("file://") + p;
}

wxString UriToPath(const wxString& uri)
{
    wxString u = uri;
    if (u.StartsWith(_T("file://")))
        u.Remove(0, 7);
    while (u.StartsWith(_T("/")) && u.length() > 2 && u[2] == _T(':'))
        u.Remove(0, 1);
    if (u.StartsWith(_T("/")))
        return wxFileName(u).GetFullPath(); // UNC path
    return u;
}

wxString MakeTextDocument(const wxString& uri)
{
    return _T("{\"textDocument\":{\"uri\":\"") + cbjx::EscapeString(uri) + _T("\"}}");
}
} // namespace lsp

// ---------------------------------------------------------------- reader thread

class LspClient::ReaderThread : public wxThread
{
    public:
        ReaderThread(LspClient* client, wxInputStream* stream)
            : wxThread(wxTHREAD_JOINABLE), m_client(client), m_stream(stream) {}

        ExitCode Entry() override
        {
            CTXLOG(_T("LSP reader: thread started"));
            std::string buffer;
            while (!TestDestroy())
            {
                // accumulate data
                if (m_stream->CanRead())
                {
                    char chunk[4096];
                    m_stream->Read(chunk, sizeof(chunk));
                    const size_t n = m_stream->LastRead();
                    if (n == 0 && m_stream->Eof())
                    {
                        CTXLOG(_T("LSP reader: EOF on stdout"));
                        break;
                    }
                    buffer.append(chunk, n);
                }
                else
                {
                    wxMilliSleep(10);
                    continue;
                }

                // try to extract complete LSP frames
                size_t consumed = ExtractFrames(buffer);
                if (consumed > 0)
                    buffer.erase(0, consumed);
            }
            // only report an unexpected exit; a deliberate Stop() must not spam the panel
            if (!m_client->m_shuttingDown)
                m_client->PostToOwner(LSP_EVT_EXITED);
            return (ExitCode)0;
        }

        /** Extract all complete "Content-Length: N\r\n\r\n<body>" frames.
         *  @return number of bytes fully consumed (leftover partial data stays). */
        size_t ExtractFrames(std::string& buffer)
        {
            size_t consumed = 0;
            while (true)
            {
                const size_t headerEnd = buffer.find("\r\n\r\n", consumed);
                if (headerEnd == std::string::npos)
                    break;
                // find Content-Length in header block
                size_t contentLength = std::string::npos;
                size_t lineStart = consumed;
                while (lineStart < headerEnd)
                {
                    size_t lineEnd = buffer.find("\r\n", lineStart);
                    if (lineEnd == std::string::npos || lineEnd > headerEnd)
                        lineEnd = headerEnd;
                    const std::string line = buffer.substr(lineStart, lineEnd - lineStart);
                    const size_t colon = line.find(':');
                    if (colon != std::string::npos)
                    {
                        std::string name = line.substr(0, colon);
                        for (char& c : name) c = static_cast<char>(std::tolower(c));
                        if (name == "content-length")
                            contentLength = std::strtoul(line.c_str() + colon + 1, nullptr, 10);
                    }
                    lineStart = lineEnd + 2;
                }
                if (contentLength == std::string::npos)
                {
                    // malformed header, skip it
                    consumed = headerEnd + 4;
                    continue;
                }
                const size_t bodyStart = headerEnd + 4;
                if (buffer.size() - bodyStart < contentLength)
                    break; // body incomplete yet
                const std::string body = buffer.substr(bodyStart, contentLength);
                m_client->HandleMessage(body);
                consumed = bodyStart + contentLength;
            }
            return consumed;
        }

    private:
        LspClient* m_client;
        wxInputStream* m_stream;
};

// ---------------------------------------------------------------- lifecycle

LspClient::LspClient(wxEvtHandler* owner) : m_owner(owner) {}

LspClient::~LspClient()
{
    Stop();
}

bool LspClient::Start(const wxString& clangdPath, const wxString& rootDir, wxString& errMsg)
{
    Stop();
    m_rootDir = rootDir;

    // Resolve what the user typed into a real executable:
    //   - a directory (e.g. "D:\llvm\bin")      -> "<dir>\clangd.exe"
    //   - a bare name (e.g. "clangd")           -> searched in PATH
    //   - a full path without extension         -> ".exe" appended on Windows
    wxString exe = lsp::ResolveClangdExecutable(clangdPath, errMsg);
    if (exe.empty())
        return false;

    wxString cmd = exe;
    if (cmd.find(' ') != wxString::npos && !cmd.StartsWith(_T('"')))
        cmd = _T("\"") + cmd + _T("\"");
    cmd << _T(" --log=error --background-index");

    m_process = new wxProcess(wxPROCESS_REDIRECT);
    const long pid = wxExecute(cmd, wxEXEC_ASYNC, m_process);
    if (pid == 0)
    {
        errMsg = wxString::Format(_("clangd could not be executed (\"%s\").\n"
                                    "Check that the file is a working clangd build."),
                                  exe);
        delete m_process;
        m_process = nullptr;
        return false;
    }
    m_pid = pid;
    m_started = true;
    m_shuttingDown = false;
    m_initialized = false;
    m_nextRequestId = 0;
    {
        wxCriticalSectionLocker lock(m_queueLock);
        m_flushed = false;
        m_pendingMethods.clear();
        m_queuedBeforeInit.clear();
    }

    wxInputStream* in = m_process->GetInputStream();
    wxOutputStream* out = m_process->GetOutputStream();
    if (!in || !out)
    {
        errMsg = _("clangd pipes were not redirected.");
        Stop();
        return false;
    }
    m_reader = new ReaderThread(this, in);
    if (m_reader->Run() != wxTHREAD_NO_ERROR)
    {
        errMsg = _("Failed to start clangd reader thread.");
        Stop();
        return false;
    }
    CTXLOG(wxString::Format(_T("LSP: clangd pid=%ld, reader thread running"), pid));

    // send "initialize" request
    cbjx::Value initParams = cbjx::Value::MakeObject();
    initParams.Add(_T("processId"), cbjx::Value::MakeNumber(wxGetProcessId()));
    initParams.Add(_T("rootPath"), cbjx::Value::MakeString(m_rootDir));
    initParams.Add(_T("rootUri"), cbjx::Value::MakeString(lsp::FileUri(m_rootDir)));
    initParams.Add(_T("clientName"), cbjx::Value::MakeString(_T("codeblocks-context-plugin")));
    cbjx::Value caps = cbjx::Value::MakeObject();
    cbjx::Value general = cbjx::Value::MakeObject();
    cbjx::Value encodings = cbjx::Value::MakeArray();
    encodings.Push(cbjx::Value::MakeString(_T("utf-8")));
    general.Add(_T("positionEncodings"), encodings);
    caps.Add(_T("general"), general);
    // request the nested DocumentSymbol form (with "range"/"children") instead of the
    // flat SymbolInformation list, which the complete-symbol display mode relies on
    cbjx::Value textDocument = cbjx::Value::MakeObject();
    cbjx::Value documentSymbol = cbjx::Value::MakeObject();
    documentSymbol.Add(_T("hierarchicalDocumentSymbolSupport"), cbjx::Value::MakeBool(true));
    textDocument.Add(_T("documentSymbol"), documentSymbol);
    caps.Add(_T("textDocument"), textDocument);
    initParams.Add(_T("capabilities"), caps);

    // send "initialize" request. It must bypass the pre-init queue: the queue is
    // flushed by the initialize *response*, so queueing initialize itself would deadlock.
    m_nextRequestId = 1;
    {
        wxCriticalSectionLocker lock(m_queueLock);
        m_pendingMethods[1] = _T("initialize");
    }
    WriteMessage(MakeRequestMessage(1, _T("initialize"), initParams.Serialize()));
    CTXLOG(_T("LSP >>> id=1 initialize"));
    return true;
}

void LspClient::Stop()
{
    if (!m_started)
        return;
    m_shuttingDown = true;

    // ask clangd to exit while the pipes are still open (it closes stdout on exit)
    if (m_pid != 0)
        SendNotification(_T("exit"), _T("{}"));

    if (m_reader)
    {
        m_reader->Delete();
        m_reader->Wait();
        delete m_reader;
        m_reader = nullptr;
    }

    if (m_pid != 0)
    {
        wxMilliSleep(50);
        if (wxProcess::Exists(m_pid))
        {
            wxProcess::Kill(m_pid, wxSIGTERM);
            wxMilliSleep(100);
            if (wxProcess::Exists(m_pid))
                wxProcess::Kill(m_pid, wxSIGKILL);
        }
        m_pid = 0;
    }

    if (m_process)
    {
        delete m_process;
        m_process = nullptr;
    }
    m_started = false;
    m_initialized = false;
    wxCriticalSectionLocker lock(m_queueLock);
    m_flushed = false;
    m_pendingMethods.clear();
    m_queuedBeforeInit.clear();
    CTXLOG(_T("LSP: stopped"));
}

void LspClient::PostToOwner(const wxEventTypeTag<wxThreadEvent>& evtType,
                            const wxString& payload, int id)
{
    wxThreadEvent* evt = new wxThreadEvent(evtType);
    evt->SetString(payload);
    evt->SetInt(id);
    wxQueueEvent(m_owner, evt);
}

// ---------------------------------------------------------------- messaging

void LspClient::WriteMessage(const std::string& utf8Body)
{
    if (!m_process || !m_process->GetOutputStream())
        return;
    wxOutputStream* out = m_process->GetOutputStream();
    char header[64];
    const int headerLen = std::snprintf(header, sizeof(header),
                                        "Content-Length: %u\r\n\r\n",
                                        static_cast<unsigned>(utf8Body.size()));
    WriteAll(out, header, static_cast<size_t>(headerLen));
    WriteAll(out, utf8Body.data(), utf8Body.size());
    out->Sync();
    if (!out->IsOk())
        CTXLOG(wxString::Format(_T("LSP: write FAILED (%d bytes body)"), (int)utf8Body.size()));
}

void LspClient::WriteAll(wxOutputStream* out, const void* data, size_t len)
{
    // wx sets the child's stdin pipe to PIPE_NOWAIT (see wxPipeOutputStream). When the
    // pipe buffer (4 KB by default) is full, wxPipeOutputStream::OnSysWrite returns
    // after writing 0 bytes *without* reporting an error, so a plain Write() silently
    // truncates any message larger than the buffer and desyncs the whole LSP stream.
    // Loop until everything is written, giving clangd time to drain the pipe.
    const char* p = static_cast<const char*>(data);
    int idleSpins = 0;
    while (len > 0 && !m_shuttingDown)
    {
        out->Write(p, len);
        const size_t written = out->LastWrite();
        if (!out->IsOk())
            return; // caller reports the failure
        if (written == 0)
        {
            // pipe full: wait for the reader to consume data; bail out after ~10 s
            if (++idleSpins > 1000)
            {
                CTXLOG(_T("LSP: stdin pipe stalled for 10 s, dropping message"));
                return;
            }
            wxMilliSleep(10);
            continue;
        }
        idleSpins = 0;
        p += written;
        len -= written;
    }
}

void LspClient::CompleteInitialization()
{
    if (m_shuttingDown)
        return;
    wxCriticalSectionLocker lock(m_queueLock);
    // "initialized" must precede everything that was queued during the handshake
    // (LSP spec: the client must not send requests before "initialized"). Write it
    // directly instead of via SendNotification(), which would append it to the queue.
    WriteMessage(cbjx::ToUtf8(_T("{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}")));
    CTXLOG(_T("LSP >>> initialized"));
    m_flushed = true;
    for (const std::string& msg : m_queuedBeforeInit)
        WriteMessage(msg);
    m_queuedBeforeInit.clear();
}

std::string LspClient::MakeRequestMessage(int id, const wxString& method, const wxString& paramsJson)
{
    wxString msg;
    msg << _T("{\"jsonrpc\":\"2.0\",\"id\":") << id
        << _T(",\"method\":\"") << method << _T("\",\"params\":") << paramsJson << _T("}");
    return cbjx::ToUtf8(msg);
}

int LspClient::SendRequest(const wxString& method, const wxString& paramsJson)
{
    const int id = ++m_nextRequestId;
    const std::string utf8 = MakeRequestMessage(id, method, paramsJson);

    {
        wxCriticalSectionLocker lock(m_queueLock);
        m_pendingMethods[id] = method;
        // decide under the lock: once the queue has been flushed, write directly
        if (m_flushed)
            WriteMessage(utf8);
        else
            m_queuedBeforeInit.push_back(utf8);
    }
    CTXLOG(wxString::Format(_T("LSP >>> id=%d %s"), id, method));
    return id;
}

wxString LspClient::TakeMethodForId(int id)
{
    wxCriticalSectionLocker lock(m_queueLock);
    auto it = m_pendingMethods.find(id);
    if (it == m_pendingMethods.end())
        return wxEmptyString;
    const wxString method = it->second;
    m_pendingMethods.erase(it);
    return method;
}

void LspClient::SendNotification(const wxString& method, const wxString& paramsJson)
{
    wxString msg;
    msg << _T("{\"jsonrpc\":\"2.0\",\"method\":\"") << method
        << _T("\",\"params\":") << paramsJson << _T("}");
    const std::string utf8 = cbjx::ToUtf8(msg);

    {
        wxCriticalSectionLocker lock(m_queueLock);
        if (method == _T("exit") || m_flushed)
            WriteMessage(utf8);
        else
            m_queuedBeforeInit.push_back(utf8);
    }
    CTXLOG(_T("LSP >>> ") + method);
}

void LspClient::HandleMessage(const std::string& utf8Body)
{
    cbjx::Value root;
    if (!cbjx::Parse(utf8Body, root) || !root.IsObject())
    {
        CTXLOG(_T("LSP <<< (unparseable frame, ") + wxString::Format(_T("%d bytes"), (int)utf8Body.size()) + _T(")"));
        return;
    }

    // response to our request?
    const cbjx::Value* idVal = root.Find(_T("id"));
    if (idVal && (idVal->IsNumber() || idVal->IsString()))
    {
        const int id = idVal->IsNumber() ? static_cast<int>(idVal->GetNumber()) : -1;
        // if this is the initialize response, mark as initialized
        if (!m_initialized && id >= 0)
        {
            bool expected = false;
            if (m_initialized.compare_exchange_strong(expected, true))
                PostToOwner(LSP_EVT_INITIALIZED);
        }
        CTXLOG(wxString::Format(_T("LSP <<< id=%d %s"), id,
                                wxString::FromUTF8(utf8Body.data(), utf8Body.size()).Left(300)));
        PostToOwner(LSP_EVT_RESPONSE, wxString::FromUTF8(utf8Body.data(), utf8Body.size()), id);
    }
    else
    {
        // server notifications (publishDiagnostics etc.) are logged, then ignored
        const cbjx::Value* m = root.Find(_T("method"));
        CTXLOG(_T("LSP <<< notification ") + (m ? m->GetString() : wxString(_T("(unknown)"))));
    }
}
