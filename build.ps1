# Build script for the Context Code::Blocks plugin (64-bit, MinGW-w64).
# Prerequisites (paths are auto-detected; override with env vars if needed):
#   - MinGW-w64 g++ 64-bit
#   - CB 25.03 SDK headers  -> _vendor/codeblocks_25.03/src/include
#   - wxWidgets 3.2.6 headers -> _vendor/wxWidgets-3.2.6/include
#   - import libraries generated from the host CB/wx DLLs -> _vendor/libs
$ErrorActionPreference = 'Stop'

$Root     = Split-Path -Parent $MyInvocation.MyCommand.Path
$Vendor   = Join-Path (Split-Path -Parent $Root) '_vendor'
$Src      = Join-Path $Root 'src'
$OutDir   = Join-Path $Root 'build\bin'
$Gxx      = 'D:\IDE\MinGW\mingw64\bin\g++.exe'

$CbInc  = Join-Path $Vendor 'codeblocks_25.03\src\include'
$CbTinyXml = Join-Path $CbInc 'tinyxml'
$SciInc = Join-Path $Vendor 'codeblocks_25.03\src\sdk\wxscintilla\include'
$WxInc  = Join-Path $Vendor 'wxWidgets-3.2.6\include'
$WxSetup = Join-Path $Vendor 'wxsetup'
$Libs   = Join-Path $Vendor 'libs'

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$defines = @('-D__WXMSW__','-DWXUSINGDLL','-D_UNICODE','-DUNICODE','-DNDEBUG','-DCB_PRECOMP','-DBUILDING_PLUGIN')
$includes = @("-I$CbInc","-I$CbTinyXml","-I$SciInc","-I$WxInc","-I$WxSetup")
$warns = @('-Wall','-Wno-unknown-pragmas','-Wno-unused-parameter')
$cppflags = @('-std=gnu++17','-O2')

$sources = Get-ChildItem $Src -Filter *.cpp | ForEach-Object { $_.FullName }

# CRITICAL ABI notes (see docs: the plugin DLL shares the heap with the host):
#   -lucrt            host CB 25.03 is built with MSYS2 UCRT GCC (api-ms-win-crt-*). Our MinGW
#                     defaults to MSVCRT; mixing the two CRTs corrupts the heap (0xC0000374)
#                     because wxString buffers allocated by the host get freed by our CRT.
#   (no -static-*)   host uses dynamic libgcc/libstdc++; a statically linked copy inside the
#                     plugin creates a second set of C++ runtime globals (exceptions, locales).
$libFlags = @(
  "-L$Libs",
  '-lcodeblocks-0',
  '-lwxmsw32u_core_gcc_custom',
  '-lwxmsw32u_aui_gcc_custom',
  '-lwxmsw32u_propgrid_gcc_custom',
  '-lwxbase32u_gcc_custom',
  '-lwxbase32u_net_gcc_custom',
  '-lwxbase32u_xml_gcc_custom',
  '-lucrt',
  '-lrpcrt4','-loleaut32','-lole32','-luuid','-lwinmm',
  '-lgdi32','-lcomctl32','-lcomdlg32','-lshell32','-ladvapi32',
  '-luser32','-lkernel32','-lshlwapi','-lversion','-lwinspool'
)

$dll = Join-Path $OutDir 'context_plugin.dll'
$args = @('-shared') + $cppflags + $warns + $defines + $includes + $sources + @("-o$dll") + $libFlags

Write-Host "Compiling $($sources.Count) sources..."
& $Gxx @args
if ($LASTEXITCODE -ne 0) { throw "g++ failed with exit code $LASTEXITCODE" }
Write-Host "Built: $dll"
