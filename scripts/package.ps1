param(
  [ValidateSet("Release","Debug")]
  [string]$Config = "Release",

  [string]$BuildDir = "build/Desktop_Qt_6_8_0_MinGW_64_bit-Release",
  [string]$OutDir = "dist/Relay",
  [string]$ZipName = "dist/Relay-win64.zip"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path $PSScriptRoot -Parent

Push-Location $Root
try {
  & (Join-Path $PSScriptRoot "build.ps1") -Config $Config -Build

  $buildPath = Join-Path $Root $BuildDir
  $exe = Join-Path $buildPath "Relay.exe"
  if (-not (Test-Path $exe)) {
    throw "Build output not found: $exe"
  }

  $outPath = Join-Path $Root $OutDir
  if (Test-Path $outPath) {
    Remove-Item -Recurse -Force $outPath
  }
  New-Item -ItemType Directory -Path $outPath | Out-Null

  Copy-Item $exe $outPath

  $dlls = @(
    "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll",
    "Qt6Network.dll", "Qt6Svg.dll",
    "libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"
  )
  foreach ($dll in $dlls) {
    $src = Join-Path $buildPath $dll
    if (Test-Path $src) {
      Copy-Item $src $outPath
    }
  }

  $pluginDirs = @("platforms", "styles", "imageformats", "iconengines", "generic", "networkinformation", "tls")
  foreach ($dir in $pluginDirs) {
    $src = Join-Path $buildPath $dir
    if (Test-Path $src) {
      Copy-Item $src (Join-Path $outPath $dir) -Recurse
    }
  }

  $readmePath = Join-Path $outPath "README.txt"
  @(
    "Relay",
    "",
    "Functions:",
    "  1. Auto-switch the default audio output while a watched process runs",
    "  2. While a watched process runs: enable WiFi, confirm the network is up, then disable Ethernet (restored on exit)",
    "  3. Use an Android phone as a Windows microphone (USB + adb)",
    "  4. Report host status (CPU/memory/GPU) to the K20 desk screen gateway",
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


  $zipPath = Join-Path $Root $ZipName
  $zipDir = Split-Path $zipPath -Parent
  if (-not (Test-Path $zipDir)) {
    New-Item -ItemType Directory -Path $zipDir | Out-Null
  }
  if (Test-Path $zipPath) {
    Remove-Item -Force $zipPath
  }

  Compress-Archive -Path (Join-Path $outPath "*") -DestinationPath $zipPath -Force

  $sizeMb = [math]::Round((Get-Item $zipPath).Length / 1MB, 1)
  Write-Host ""
  Write-Host "Package ready:" -ForegroundColor Green
  Write-Host "  Folder: $outPath"
  Write-Host "  Zip:    $zipPath ($sizeMb MB)"
} finally {
  Pop-Location
}
