# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# After an x64 build, run this script from PowerShell with ssh2 installed
# in the test directory or available on NODE_PATH. No sshd or user account needed.
param(
    [string]$Runtime = 'bun'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path
$deps = "$root\obj\x64\vcpkg\x64-windows-static"
$output = "$root\obj\m2-sftp-qa"
New-Item -ItemType Directory -Path $output -Force | Out-Null

if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
}
Push-Location $output
try {
    & cl.exe /nologo /std:c++20 /EHsc /MT /utf-8 /W4 "/I$deps\include" "$PSScriptRoot\Loopback.cpp" /link "/LIBPATH:$deps\lib" ole32.lib windowsapp.lib
    if ($LASTEXITCODE) { throw 'Loopback test build failed' }
    $imports = & dumpbin.exe /nologo /dependents Loopback.exe
    if ($LASTEXITCODE -or ($imports -match 'ssh2.*\.dll')) { throw 'Expected a static libssh2 build' }
    & $Runtime "$PSScriptRoot\server.cjs" "$output\Loopback.exe"
    if ($LASTEXITCODE) { throw 'Loopback test failed' }
}
finally {
    Pop-Location
}
