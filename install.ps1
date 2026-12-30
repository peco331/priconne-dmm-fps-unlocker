param(
    [string]$GameDir = "",
    [switch]$OverwriteConfig
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $GameDir) {
    $dmmCnf = Join-Path $env:APPDATA "dmmgameplayer5\dmmgame.cnf"
    if (Test-Path $dmmCnf) {
        $cfg = Get-Content -Raw -Encoding UTF8 $dmmCnf | ConvertFrom-Json
        $entry = $cfg.contents | Where-Object { $_.productId -eq "priconner" } | Select-Object -First 1
        if ($entry -and $entry.detail.path) {
            $GameDir = $entry.detail.path
        }
    }
}

if (-not $GameDir -or -not (Test-Path (Join-Path $GameDir "PrincessConnectReDive.exe"))) {
    throw "未找到日服 DMM 客户端目录，请通过 -GameDir 手动指定包含 PrincessConnectReDive.exe 的目录。"
}

# Support both source build layout (dist\dxgi.dll) and unpacked release zip layout (dxgi.dll)
$dllCandidates = @(
    (Join-Path $Root "dist\dxgi.dll"),
    (Join-Path $Root "dxgi.dll")
)
$dllSrc = $dllCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $dllSrc) {
    throw "未找到 dxgi.dll，请先运行 build.ps1 或下载发布压缩包。"
}

$iniCandidates = @(
    (Join-Path (Split-Path -Parent $dllSrc) "pcr_fps.ini"),
    (Join-Path $Root "pcr_fps.ini")
)
$iniSrc = $iniCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

$running = Get-Process -Name "PrincessConnectReDive" -ErrorAction SilentlyContinue
if ($running) {
    Write-Warning "检测到 PrincessConnectReDive.exe 正在运行 (PID=$($running.Id))。请先关闭游戏再安装或覆盖 dxgi.dll。"
}

Copy-Item -Force $dllSrc (Join-Path $GameDir "dxgi.dll")
$iniDst = Join-Path $GameDir "pcr_fps.ini"
if ($iniSrc -and ($OverwriteConfig -or -not (Test-Path $iniDst))) {
    Copy-Item -Force $iniSrc $iniDst
    Write-Host "已写入默认配置: $iniDst"
} elseif (Test-Path $iniDst) {
    Write-Host "保留现有配置: $iniDst"
}

Write-Host "安装完成: $GameDir\dxgi.dll"
Write-Host "通过 DMMGamePlayer 启动游戏后生效；卸载可运行 uninstall.ps1 或删除 dxgi.dll。"
