#Requires -RunAsAdministrator
<#
  cleanup-virtual-audio.ps1
  Remove unused virtual audio devices and drivers left on this machine.

  PRESERVED (do not touch):
    - VB-Audio Virtual Cable / CABLE Input / CABLE Output   (Relay dependency)
    - Realtek High Definition Audio                        (motherboard sound card)
    - NVIDIA High Definition Audio                         (HDMI/DP output to monitor/projector)
    - All Bluetooth headset endpoints                      (Enco Air4 / Enco X3 / Watch / JMGO / AAAAwekko)

  REMOVED (core):
    - NVIDIA Virtual Audio Device (Wave Extensible) (WDM)  oem61.inf
    - NVIDIA Broadcast virtual microphone                  oem68.inf
    - Redmi K20 Pro USB audio         (UAC2 experiment leftover, Error state)
    - Two "Source/Sink" USB audio     (UAC2 gadget leftovers, Unknown state)

  REMOVED (optional, skipped when -KeepOptional is passed):
    - NetEase virtual audio device                         oem45.inf
    - Steam Streaming Microphone / Speakers                oem56.inf / oem83.inf

  USAGE:
    Right-click the file -> "Run with PowerShell (Administrator)"
    To keep the NetEase/Steam devices:  .\cleanup-virtual-audio.ps1 -KeepOptional

  ROLLBACK:
    Reinstall drivers from the backup folder:
      pnputil /add-driver "<backupDir>\<oem-folder>\<file>.inf" /install
    Restore audio endpoint registry:
      reg import "<backupDir>\mmdevices.reg"
    Reinstall software if needed: NVIDIA Broadcast 2.3.0 / Steam / NetEase Cloud Music.
#>
param([switch]$KeepOptional)

$ErrorActionPreference = 'Continue'
$root       = 'D:\Users\weiek\Documents\Github\Relay\dist'
$backupDir  = Join-Path $root 'audio-driver-backup-20261129'
$logPath    = Join-Path $root 'audio-cleanup-20261129.log'
New-Item -ItemType Directory -Path $backupDir -Force | Out-Null

function Log([string]$m) {
    $line = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + '  ' + $m
    Write-Host $line
    Add-Content -LiteralPath $logPath -Value $line -Encoding UTF8
}

Log "=== START (KeepOptional=$KeepOptional) ==="

# --- 1. Backup -----------------------------------------------------------------
Log "--- backup ---"
$oemAll = @('oem45.inf','oem56.inf','oem61.inf','oem68.inf','oem83.inf')
$ErrorActionPreference = 'Stop'
foreach ($oem in $oemAll) {
    $dest = Join-Path $backupDir ($oem -replace '\.inf$', '')
    try {
        $r = pnputil /export-driver $oem $dest 2>&1
        Log ("backup {0}: {1}" -f $oem, ($r -join ' | '))
    } catch {
        Log ("backup {0} FAILED: {1}" -f $oem, $_.Exception.Message)
    }
}
try {
    $r = reg export 'HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio' (Join-Path $backupDir 'mmdevices.reg') /y 2>&1
    Log ("backup MMDevices registry: " + ($r -join ' | '))
} catch {
    Log ("backup registry FAILED: " + $_.Exception.Message)
}
$ErrorActionPreference = 'Continue'

# --- 2. Remove device instances -------------------------------------------------
Log "--- remove device instances ---"
$devices = @(
    @{ Id='ROOT\UNNAMED_DEVICE\0000';                       Name='NVIDIA Virtual Audio' },
    @{ Id='ROOT\UNNAMED_DEVICE\0001';                       Name='NVIDIA Broadcast virtual mic' },
    @{ Id='USB\VID_2717&PID_FF48&MI_00\7&17A1ED7E&1&0000'; Name='Redmi K20 Pro UAC2 leftover' },
    @{ Id='USB\VID_1D6B&PID_0104&MI_00\7&68024A5&0&0000';  Name='UAC2 gadget Source/Sink (1)' },
    @{ Id='USB\VID_18D1&PID_2D03&MI_00\7&359DC925&0&0000'; Name='UAC2 gadget Source/Sink (2)' }
)
if (-not $KeepOptional) {
    $devices += @(
        @{ Id='ROOT\MEDIA\0000';                    Name='NetEase virtual audio' },
        @{ Id='ROOT\STEAMSTREAMINGMICROPHONE\0000'; Name='Steam Streaming Microphone' },
        @{ Id='ROOT\STEAMSTREAMINGSPEAKERS\0000';   Name='Steam Streaming Speakers' }
    )
}
foreach ($d in $devices) {
    $r = pnputil /remove-device $d.Id 2>&1
    Log ("remove {0}: {1}" -f $d.Name, ($r -join ' | '))
}

# --- 3. Delete driver packages --------------------------------------------------
Log "--- delete driver packages ---"
$drivers = @('oem61.inf','oem68.inf')
if (-not $KeepOptional) { $drivers += @('oem45.inf','oem56.inf','oem83.inf') }
foreach ($oem in $drivers) {
    $r = pnputil /delete-driver $oem /uninstall /force 2>&1
    Log ("delete-driver {0}: {1}" -f $oem, ($r -join ' | '))
}

# --- 4. Verify ------------------------------------------------------------------
Log "--- verify ---"
$left = Get-PnpDevice -Class MEDIA -ErrorAction SilentlyContinue |
        Where-Object { $_.FriendlyName -match 'NVIDIA Virtual Audio|NVIDIA Broadcast|NetEase|网易|Steam Streaming' }
if ($left) { $left | ForEach-Object { Log ("  STILL PRESENT: " + $_.FriendlyName) } }
else { Log "  no target MEDIA devices left" }

Get-PnpDevice -Class AudioEndpoint -ErrorAction SilentlyContinue |
    Where-Object { $_.FriendlyName -match 'CABLE' } |
    ForEach-Object { Log ("  CABLE endpoint: " + $_.Status + ' ' + $_.FriendlyName) }

Log "=== DONE ==="
