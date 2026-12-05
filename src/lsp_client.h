/*
 * LSP client for clangd (one instance per project).
 * Runs a reader thread; responses are marshalled to the owner handler
 * (usually the main/GUI thread) via wxQueueEvent.
 */
#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>
#include <wx/event.h>
#include <wx/process.h>
#include <wx/string.h>
#include <wx/thread.h>

#include "json_utils.h"

// Custom events posted to the owner handler
wxDECLARE_EVENT(LSP_EVT_RESPONSE, wxThreadEvent);     // response to a request (id + raw json)
wxDECLARE_EVENT(LSP_EVT_INITIALIZED, wxThreadEvent);  // initialize handshake completed
wxDECLARE_EVENT(LSP_EVT_EXITED, wxThreadEvent);       // clangd process terminated

namespace lsp
{
/** Turn the string from the settings page into an existing executable path.
 *  Accepts a bare name ("clangd", searched in PATH), a directory
 *  ("D:\llvm\bin" -> "D:\llvm\bin\clangd.exe") or a full path (".exe" optional).
 *  @return the resolved absolute path, or an empty string (errMsg explains why) */
wxString ResolveClangdExecutable(const wxString& setting, wxString& errMsg);
}

class LspClient
{
    public:
        explicit LspClient(wxEvtHandler* owner);
        ~LspClient();

        /** Spawn clangd and send the initialize request.
         *  @param clangdPath executable path (or bare name found in PATH)
         *  @param rootDir project root directory (absolute)
         *  @param errMsg filled with a human readable error when returning false
         */
        bool Start(const wxString& clangdPath, const wxString& rootDir, wxString& errMsg);
        void Stop();

        bool IsRunning() const { return m_started && !m_shuttingDown; }
        bool IsInitialized() const { return m_initialized; }
        const wxString& GetRootDir() const { return m_rootDir; }

        /** Look up the method a response id belongs to ("" if unknown/consumed).
         *  Each id is returned once so late/duplicate responses can't be misrouted. */
        wxString TakeMethodForId(int id);

        /** Send a request; returns its id (>=1). Response arrives as LSP_EVT_RESPONSE. */
        int SendRequest(const wxString& method, const wxString& paramsJson);

        /** Send a notification (no response). Queued until initialize completes. */
        void SendNotification(const wxString& method, const wxString& paramsJson);

        /** Called by owner (main thread) after LSP_EVT_INITIALIZED: flushes queued messages. */
        void CompleteInitialization();

    private:
        class ReaderThread;
        friend class ReaderThread;

        void WriteMessage(const std::string& utf8Body);
        /** Write exactly len bytes, retrying while the (non-blocking) pipe is full. */
        void WriteAll(wxOutputStream* out, const void* data, size_t len);
        static std::string MakeRequestMessage(int id, const wxString& method, const wxString& paramsJson);
        void HandleMessage(const std::string& utf8Body); // reader-thread context
        void PostToOwner(const wxEventTypeTag<wxThreadEvent>& evtType,
                         const wxString& payload = wxEmptyString, int id = 0);

        wxEvtHandler* m_owner = nullptr;
        wxProcess* m_process = nullptr;
        long m_pid = 0;
        ReaderThread* m_reader = nullptr;

        wxString m_rootDir;
        bool m_started = false;
        std::atomic<bool> m_shuttingDown{ false };
        std::atomic<bool> m_initialized{ false };

        int m_nextRequestId = 0;
        bool m_flushed = false;                       // initialize handshake done, queue flushed
        std::map<int, wxString> m_pendingMethods;     // id -> method (for routing responses)
        std::vector<std::string> m_queuedBeforeInit; // messages waiting for initialize
        wxCriticalSection m_queueLock;
};

// Helpers to build LSP structures
namespace lsp
{
wxString FileUri(const wxString& path);          // "file:///D:/a/b.cpp"
wxString UriToPath(const wxString& uri);         // reverse
wxString MakeTextDocument(const wxString& uri);  // {"textDocument":{"uri":"..."}}
}
