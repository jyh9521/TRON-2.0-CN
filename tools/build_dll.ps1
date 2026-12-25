# Compile the string-table host DLL and the offline engine test (x86, MSVC Build Tools).
param([string]$Out = "build/bin")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$output = [IO.Path]::GetFullPath((Join-Path $root $Out))
New-Item -ItemType Directory -Force -Path $output | Out-Null
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "MSVC x86 build tools not found" }
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
$cmd = Join-Path $output "build.cmd"
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "$output"
cl /nologo /std:c++17 /W4 /WX /O2 /MT /GS- /EHsc /LD /utf-8 /Brepro "$root\src\cres.cpp" /link /OUT:cres_code.dll /BASE:0x20000000 /DYNAMICBASE:NO /SAFESEH:NO /INCREMENTAL:NO /Brepro user32.lib winmm.lib imm32.lib || exit /b 1
cl /nologo /std:c++17 /W4 /WX /O2 /MT /EHsc /utf-8 /Brepro "$root\tests\engine_host.cpp" /link /OUT:engine_host.exe /BASE:0x30000000 /FIXED /DYNAMICBASE:NO /SAFESEH:NO /INCREMENTAL:NO /Brepro user32.lib || exit /b 1
"@ | Set-Content -Encoding Default $cmd
& cmd.exe /c $cmd
if ($LASTEXITCODE) { throw "build failed" }
