# Deploy the built plugin into the Code::Blocks 25.03 installation.
$Root    = Split-Path -Parent $MyInvocation.MyCommand.Path
$Dll     = Join-Path $Root 'build\bin\context_plugin.dll'
$Res     = Join-Path $Root 'res\context_plugin.zip'
$Plugins = 'D:\IDE\CodeBlocks-25.03-Turbo-25.03-turbo.1-win64-portable\share\CodeBlocks\plugins'

if (-not (Test-Path $Dll)) { throw "plugin not built: $Dll" }
New-Item -ItemType Directory -Force -Path $Plugins | Out-Null
Copy-Item $Dll $Plugins -Force
Copy-Item $Res $Plugins -Force
Write-Host "Deployed to $Plugins"
