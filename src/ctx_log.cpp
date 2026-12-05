#include <sdk.h>
#include "ctx_log.h"

#include <wx/datetime.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/utils.h>

#include <atomic>
#include <cstdio>

namespace
{
std::atomic<bool> g_enabled{ false };
wxCriticalSection g_lock;
wxString g_path;

bool EnvFlagSet()
{
    const wxString v = wxGetenv(_T("CB_CONTEXT_PLUGIN_LOG"));
    return !v.empty() && v != _T("0") && v.Lower() != _T("false");
}
} // namespace

namespace ctxlog
{
void Init()
{
    g_path = wxGetenv(_T("TEMP"));
    if (g_path.empty())
        g_path = _T(".");
    g_path << wxFILE_SEP_PATH << _T("cb_context_plugin.log");

    // start a fresh log on every Code::Blocks start
    if (EnvFlagSet())
    {
        wxFile f;
        if (f.Open(g_path, wxFile::write))
            f.Close();
        g_enabled = true;
    }
}

void SetEnabled(bool enabled)
{
    if (enabled && !g_enabled)
    {
        // freshly enabled: truncate so the log starts here
        wxCriticalSectionLocker lock(g_lock);
        wxFile f;
        if (f.Open(g_path, wxFile::write))
            f.Close();
    }
    g_enabled = enabled;
}

bool IsEnabled()
{
    return g_enabled;
}

void Log(const wxString& msg)
{
    wxCriticalSectionLocker lock(g_lock);
    wxFile f;
    if (!f.Open(g_path, wxFile::write_append))
        return;
    const wxString line = wxDateTime::Now().Format(_T("%H:%M:%S.%l ")) + msg + _T("\n");
    const wxScopedCharBuffer utf8 = line.ToUTF8();
    if (utf8.data())
        f.Write(utf8.data(), utf8.length());
}
} // namespace ctxlog
