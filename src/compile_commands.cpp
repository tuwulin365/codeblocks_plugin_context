#include <sdk.h>

#include "compile_commands.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/utils.h>

#include <cbproject.h>
#include <compiler.h>
#include <compilerfactory.h>
#include <compileoptionsbase.h>
#include <configmanager.h>
#include <globals.h>
#include <manager.h>
#include <projectbuildtarget.h>
#include <projectfile.h>

#include "json_utils.h"

namespace
{
wxString NormalizeDir(const wxString& dir, const wxString& base)
{
    if (dir.empty())
        return dir;
    if (wxFileName(dir).IsAbsolute())
        return wxFileName::DirName(dir).GetPath();
    return wxFileName::DirName(base + wxFILE_SEP_PATH + dir).GetPath();
}

/** Convert a compiler flag string to something clangd accepts:
 *  global vars $(#VAR) / $(VAR) are expanded by Code::Blocks via MacroManager;
 *  we do a best-effort pass and drop flags we cannot resolve. */
wxString SanitizeFlag(const wxString& flag)
{
    if (flag.empty())
        return flag;
    if (flag.find(_T("$(")) != wxString::npos)
        return wxEmptyString; // unresolvable in v1
    return flag;
}
} // namespace

bool ccgen::Generate(cbProject* project, const wxString& dbPath, wxString& errMsg)
{
    if (!project)
    {
        errMsg = _("No project.");
        return false;
    }

    // pick the active target (fallback: first target)
    const wxString activeName = project->GetActiveBuildTarget();
    ProjectBuildTarget* target = nullptr;
    for (int i = 0; i < project->GetBuildTargetsCount(); ++i)
    {
        ProjectBuildTarget* t = project->GetBuildTarget(i);
        if (t && (t->GetTitle() == activeName || target == nullptr))
            target = t;
        if (target && target->GetTitle() == activeName)
            break;
    }
    if (!target)
    {
        errMsg = _("Project has no build target.");
        return false;
    }

    const wxString baseDir = project->GetBasePath();

    Compiler* compiler = CompilerFactory::GetCompiler(target->GetCompilerID());
    if (!compiler)
        compiler = CompilerFactory::GetDefaultCompiler();
    if (!compiler)
    {
        errMsg = _("No compiler configured.");
        return false;
    }
    const CompilerPrograms& progs = compiler->GetPrograms();

    // merge include dirs: project + target
    wxArrayString includeDirs;
    for (const wxString& d : project->GetIncludeDirs())
        includeDirs.push_back(NormalizeDir(d, baseDir));
    for (const wxString& d : target->GetIncludeDirs())
        includeDirs.push_back(NormalizeDir(d, baseDir));

    // merge compiler options: project + target
    wxArrayString flags;
    for (const wxString& f : project->GetCompilerOptions())
    {
        const wxString s = SanitizeFlag(f);
        if (!s.empty())
            flags.push_back(s);
    }
    for (const wxString& f : target->GetCompilerOptions())
    {
        const wxString s = SanitizeFlag(f);
        if (!s.empty())
            flags.push_back(s);
    }

    cbjx::Value arr = cbjx::Value::MakeArray();
    for (int i = 0; i < project->GetFilesCount(); ++i)
    {
        ProjectFile* pf = project->GetFile(i);
        if (!pf || !pf->compile)
            continue;

        const wxString full = pf->file.GetFullPath();
        if (full.empty())
            continue;
        const wxString ext = wxFileName(full).GetExt().Lower();
        if (ext == _T("o") || ext == _T("obj") || ext == _T("rc") || ext == _T("res"))
            continue;

        wxString exe = (ext == _T("c")) ? progs.C : progs.CPP;
        if (exe.empty())
            exe = (ext == _T("c")) ? _T("gcc") : _T("g++");

        // build command line
        wxString cmd = _T("\"") + exe + _T("\"");
        for (const wxString& f : flags)
            cmd << _T(" ") << f;
        for (const wxString& d : includeDirs)
            cmd << _T(" -I\"") << d << _T("\"");
        cmd << _T(" -c \"") << full << _T("\"");

        cbjx::Value entry = cbjx::Value::MakeObject();
        entry.Add(_T("directory"), cbjx::Value::MakeString(baseDir));
        entry.Add(_T("file"), cbjx::Value::MakeString(full));
        entry.Add(_T("command"), cbjx::Value::MakeString(cmd));
        arr.Push(entry);
    }

    if (arr.arr.empty())
    {
        errMsg = _("Project contains no compilable C/C++ source files.");
        return false;
    }

    wxString doc = _T("[\n");
    for (size_t i = 0; i < arr.arr.size(); ++i)
    {
        doc << _T(" ") << arr.arr[i].Serialize();
        if (i + 1 < arr.arr.size())
            doc << _T(",");
        doc << _T("\n");
    }
    doc << _T("]\n");

    wxFile out;
    if (!out.Open(dbPath, wxFile::write) || !out.Write(cbjx::ToUtf8(doc)) )
    {
        errMsg = wxString::Format(_("Cannot write %s"), dbPath);
        return false;
    }
    out.Close();
    return true;
}
