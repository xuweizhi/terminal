# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.
# Run after the x64 build has restored WIL. Only uses the local test directory.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path
$output = "$root\obj\m3-log-qa"
New-Item -ItemType Directory -Path $output -Force | Out-Null
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
}
Push-Location $output
try {
    & cl.exe /nologo /std:c++20 /EHsc /MT /utf-8 /W4 /WX "/I$root\obj\x64\vcpkg\x64-windows-static\include" "$PSScriptRoot\Tests.cpp" /link ole32.lib
    if ($LASTEXITCODE) { throw 'Session log tests failed to build' }
    & .\Tests.exe
    if ($LASTEXITCODE) { throw 'Session log tests failed' }
}
finally {
    Pop-Location
}
