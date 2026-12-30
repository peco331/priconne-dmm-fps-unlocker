param(
    [string]$GameDir = "",
    [switch]$RemoveConfig
)

$ErrorActionPreference = "Stop"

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

if (-not $GameDir -or -not (Test-Path $GameDir)) {
    throw "未找到日服 DMM 客户端目录，请通过 -GameDir 手动指定。"
}

$targets = @("dxgi.dll", "winhttp.dll", "version.dll", "pcr_fps.log")
if ($RemoveConfig) {
    $targets += "pcr_fps.ini"
}

foreach ($f in $targets) {
    $p = Join-Path $GameDir $f
    if (Test-Path $p) {
        Remove-Item -Force $p
        Write-Host "已移除: $p"
    }
}

Write-Host "卸载完成（游戏原文件无任何改动）。"
