param(
    [string]$Serial = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ToolsDir = Join-Path $RepoRoot "tools"
$AdbExe = Join-Path $ToolsDir "platform-tools\adb.exe"

if (-not (Test-Path $AdbExe)) {
    $cmd = Get-Command adb -ErrorAction SilentlyContinue
    if ($cmd) {
        $AdbExe = $cmd.Source
    }
}

if (-not (Test-Path $AdbExe)) {
    Write-Host "[check_adb] Local platform-tools not found. Downloading official Google Android platform-tools..." -ForegroundColor Yellow
    New-Item -ItemType Directory -Force -Path $ToolsDir | Out-Null
    $zipPath = Join-Path $ToolsDir "platform-tools-latest-windows.zip"
    Invoke-WebRequest -Uri "https://dl.google.com/android/repository/platform-tools-latest-windows.zip" -OutFile $zipPath -UseBasicParsing
    Expand-Archive -Path $zipPath -DestinationPath $ToolsDir -Force
    Remove-Item $zipPath -Force -ErrorAction SilentlyContinue
    $AdbExe = Join-Path $ToolsDir "platform-tools\adb.exe"
}

if (-not (Test-Path $AdbExe)) {
    Write-Error "adb.exe still missing at $AdbExe"
    exit 1
}

Write-Host "[check_adb] Using ADB: $AdbExe" -ForegroundColor Cyan
& $AdbExe start-server | Out-Null
$devLines = & $AdbExe devices -l
$devLines | ForEach-Object { Write-Host $_ }

$onlineSerials = @()
foreach ($line in $devLines) {
    if ($line -match '^([^\s]+)\s+device\b') {
        $onlineSerials += $Matches[1]
    }
}

if ($onlineSerials.Count -eq 0) {
    Write-Host "[FAIL] No authorized TR205 device found via ADB." -ForegroundColor Red
    Write-Host "Follow docs\ADB_UNLOCK_GUIDE.md: on pen 设置 -> 关于本机 -> 连续点击「序列号」 -> 输入密码 741258963 -> 开启 ADB (PID 0x0011)." -ForegroundColor Yellow
    exit 2
}

if (-not $Serial) {
    $Serial = $onlineSerials[0]
}

Write-Host "[check_adb] Probing device $Serial ..." -ForegroundColor Cyan
$arch = (& $AdbExe -s $Serial shell "uname -m").Trim()
$kernel = (& $AdbExe -s $Serial shell "uname -r").Trim()
$model = (& $AdbExe -s $Serial shell "grep -m1 'model' /proc/device-tree/model 2>/dev/null | tr -d '\0\r\n' || true").Trim()

[PSCustomObject]@{
    ok = ($arch -eq "aarch64")
    adb_exe = $AdbExe
    serial = $Serial
    arch = $arch
    kernel = $kernel
    model = $model
} | ConvertTo-Json -Depth 3

if ($arch -ne "aarch64") {
    Write-Host "[WARN] Expected aarch64 TR205 device, got arch=$arch" -ForegroundColor Yellow
    exit 3
}