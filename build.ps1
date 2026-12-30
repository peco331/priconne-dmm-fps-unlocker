$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"
$DistDir = Join-Path $Root "dist"
New-Item -ItemType Directory -Force -Path $BuildDir, $DistDir | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "VS2022 Build Tools (x64) not found."
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"

$cmd = @"
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$BuildDir"

ml64 /nologo /c /Fo"$BuildDir\dxgi_proxy_asm.obj" "$Root\src\dxgi_proxy.asm"
if errorlevel 1 exit /b 1

cl /nologo /c /O2 /MT /W3 /utf-8 /DWIN32_LEAN_AND_MEAN /I"$Root\third_party\minhook\include" /Fo"$BuildDir\\" ^
  "$Root\third_party\minhook\src\buffer.c" ^
  "$Root\third_party\minhook\src\hook.c" ^
  "$Root\third_party\minhook\src\trampoline.c" ^
  "$Root\third_party\minhook\src\hde\hde64.c"
if errorlevel 1 exit /b 1

cl /nologo /c /O2 /MT /EHsc /std:c++17 /W4 /utf-8 /DWIN32_LEAN_AND_MEAN /I"$Root\third_party\minhook\include" /I"$Root\src" /Fo"$BuildDir\\" ^
  "$Root\src\dxgi_proxy.cpp" ^
  "$Root\src\config.cpp" ^
  "$Root\src\main.cpp"
if errorlevel 1 exit /b 1

link /nologo /DLL /DEF:"$Root\src\dxgi.def" /IMPLIB:"$BuildDir\dxgi.lib" /OUT:"$DistDir\dxgi.dll" ^
  "$BuildDir\dxgi_proxy_asm.obj" ^
  "$BuildDir\dxgi_proxy.obj" ^
  "$BuildDir\config.obj" ^
  "$BuildDir\main.obj" ^
  "$BuildDir\buffer.obj" ^
  "$BuildDir\hook.obj" ^
  "$BuildDir\trampoline.obj" ^
  "$BuildDir\hde64.obj" ^
  user32.lib kernel32.lib
if errorlevel 1 exit /b 1
"@

$batPath = Join-Path $BuildDir "run_build.bat"
Set-Content -Path $batPath -Value $cmd -Encoding ASCII
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

Copy-Item -Force (Join-Path $Root "pcr_fps.ini") (Join-Path $DistDir "pcr_fps.ini")
Write-Host "Build succeeded: $DistDir\dxgi.dll"
Get-Item (Join-Path $DistDir "dxgi.dll"), (Join-Path $DistDir "pcr_fps.ini") | Select-Object Name, Length, LastWriteTime
