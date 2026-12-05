/*
 * Generates a compile_commands.json from a Code::Blocks project,
 * so clangd can resolve includes/defines/flags.
 */
#pragma once

#include <wx/string.h>

class cbProject;

namespace ccgen
{
/** @param dbPath absolute path of the compile_commands.json to write
 *  @return true on success; errMsg filled on failure */
bool Generate(cbProject* project, const wxString& dbPath, wxString& errMsg);
}
