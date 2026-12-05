/*
 * Tiny file-based diagnostic log for the plugin.
 * Enabled by setting the environment variable CB_CONTEXT_PLUGIN_LOG=1 before
 * starting Code::Blocks, or permanently via Settings -> Editor -> Context
 * ("Write diagnostic log"). Log file: %TEMP%\cb_context_plugin.log
 */
#pragma once

#include <wx/string.h>

namespace ctxlog
{
/** Must be called once from the GUI thread before any Log() call. */
void Init();

/** Enable/disable at runtime (called when the settings are applied). */
void SetEnabled(bool enabled);
bool IsEnabled();

/** Append a line with timestamp. Safe to call from any thread. */
void Log(const wxString& msg);
}

// Convenience macro; compiles to a no-op-ish check when disabled at runtime.
#define CTXLOG(msg) do { if (ctxlog::IsEnabled()) ctxlog::Log(msg); } while (0)
