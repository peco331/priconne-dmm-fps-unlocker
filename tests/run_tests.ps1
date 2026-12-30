$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$BuildDir = Join-Path $Root "build"
$DistDll = Join-Path $Root "dist\dxgi.dll"
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

if (-not (Test-Path $DistDll)) {
    & (Join-Path $Root "build.ps1")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "Visual Studio C++ Build Tools (x64) not found."
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"

$testExe = Join-Path $BuildDir "test_config.exe"
$batPath = Join-Path $BuildDir "run_tests.bat"
$bat = @"
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$BuildDir"
cl /nologo /O2 /MT /EHsc /std:c++17 /W4 /utf-8 /DWIN32_LEAN_AND_MEAN /I"$Root\src" "$Root\tests\test_config.cpp" "$Root\src\config.cpp" user32.lib /Fe:"$testExe"
if errorlevel 1 exit /b 1
"$testExe"
"@
Set-Content -Path $batPath -Value $bat -Encoding ASCII
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) {
    throw "C++ config unit tests failed with exit code $LASTEXITCODE"
}

$python = Get-Command python -ErrorAction SilentlyContinue
if ($python) {
    & $python.Source (Join-Path $Root "tests\verify_dll.py") $DistDll
} else {
    & py -3 (Join-Path $Root "tests\verify_dll.py") $DistDll
}
if ($LASTEXITCODE -ne 0) {
    throw "DLL proxy verification failed with exit code $LASTEXITCODE"
}

Write-Host "All tests passed."
