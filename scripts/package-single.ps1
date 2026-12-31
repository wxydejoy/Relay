param(
  [ValidateSet("Release","Debug")]
  [string]$Config = "Release",

  [string]$BuildDir = "build/Desktop_Qt_6_8_0_MinGW_64_bit-Release",
  [string]$OutDir = "dist/Relay",
  [string]$SingleExe = "dist/Relay.exe"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path $PSScriptRoot -Parent

Push-Location $Root
try {
  & (Join-Path $PSScriptRoot "build.ps1") -Config $Config -Build

  $buildPath = Join-Path $Root $BuildDir
  $launcher = Join-Path $buildPath "RelayLauncher.exe"
  if (-not (Test-Path $launcher)) {
    throw "Launcher not found: $launcher"
  }

  $outPath = Join-Path $Root $OutDir
  if (Test-Path $outPath) { Remove-Item -Recurse -Force $outPath }
  New-Item -ItemType Directory -Path $outPath | Out-Null

  Copy-Item (Join-Path $buildPath "Relay.exe") $outPath

  $dlls = @(
    "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll",
    "Qt6Network.dll", "Qt6Svg.dll",
    "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"
  )
  foreach ($dll in $dlls) {
    $src = Join-Path $buildPath $dll
    if (Test-Path $src) { Copy-Item $src $outPath }
  }

  $pluginDirs = @("platforms", "styles", "imageformats", "iconengines", "generic", "networkinformation", "tls")
  foreach ($dir in $pluginDirs) {
    $src = Join-Path $buildPath $dir
    if (Test-Path $src) { Copy-Item $src (Join-Path $outPath $dir) -Recurse }
  }

  $readmePath = Join-Path $outPath "README.txt"
  @(
    "Relay",
    "",
    "Functions:",
    "  1. Auto-switch the default audio output while a watched process runs",
    "  2. While a watched process runs: enable WiFi, confirm the network is up, then disable Ethernet (restored on exit)",
    "  3. Report host status (CPU/memory/GPU) to the K20 desk screen gateway",
    "  4. Use an Android phone as a Windows microphone (USB + adb)",
    "",
    "Usage:",
    "  1. Run Relay.exe (UAC prompt: allow - required for adapter control)",
    "  2. [Audio] pick the target device and tick the processes to watch",
    "  3. [Network] tick the switch if needed; WiFi adapter name blank = auto detect",
    "  4. [Microphone] plug in the phone; capture starts automatically",
    "  5. [General] tick K20 reporting if needed (config: %APPDATA%\k20-desk\desk.json)",
    "",
    "Tray: right-click for restore / exit. Hotkey: Ctrl+Alt+H",
    "Requires: Windows 10/11 64-bit; administrator rights"
  ) | Set-Content -Path $readmePath -Encoding UTF8

  $zipPath = Join-Path $Root "dist\_payload.zip"
  if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
  # 用系统自带压缩，避免依赖外部 7z
  Compress-Archive -Path (Join-Path $outPath "*") -DestinationPath $zipPath -CompressionLevel Optimal -Force

  $singlePath = Join-Path $Root $SingleExe
  if (Test-Path $singlePath) { Remove-Item -Force $singlePath }

  $launcherBytes = [System.IO.File]::ReadAllBytes($launcher)
  $zipBytes = [System.IO.File]::ReadAllBytes($zipPath)
  $zipSize = [uint64]$zipBytes.Length
  $sizeBytes = [System.BitConverter]::GetBytes($zipSize)
  $magicBytes = [System.Text.Encoding]::ASCII.GetBytes("VAS1")

  $outStream = [System.IO.File]::Create($singlePath)
  try {
    $outStream.Write($launcherBytes, 0, $launcherBytes.Length)
    $outStream.Write($zipBytes, 0, $zipBytes.Length)
    $outStream.Write($sizeBytes, 0, $sizeBytes.Length)
    $outStream.Write($magicBytes, 0, $magicBytes.Length)
  } finally {
    $outStream.Close()
  }

  Remove-Item -Force $zipPath

  $sizeMb = [math]::Round((Get-Item $singlePath).Length / 1MB, 1)
  Write-Host ""
  Write-Host "Single EXE ready:" -ForegroundColor Green
  Write-Host "  $singlePath ($sizeMb MB)"
  Write-Host ""
  Write-Host "First run extracts to %LOCALAPPDATA%\Relay then starts silently in tray."
} finally {
  Pop-Location
}
