Relay

Functions:
  1. Auto-switch the default audio output while a watched process runs
  2. While a watched process runs: enable WiFi, confirm the network is up, then disable Ethernet (restored on exit)
  3. Report host status (CPU/memory/GPU) to the K20 desk screen gateway
  4. Use an Android phone as a Windows microphone (USB + adb)

Usage:
  1. Run Relay.exe (UAC prompt: allow - required for adapter control)
  2. [Audio] pick the target device and tick the processes to watch
  3. [Network] tick the switch if needed; WiFi adapter name blank = auto detect
  4. [Microphone] plug in the phone; capture starts automatically
  5. [General] tick K20 reporting if needed (config: %APPDATA%\k20-desk\desk.json)

Tray: right-click for restore / exit. Hotkey: Ctrl+Alt+H
Requires: Windows 10/11 64-bit; administrator rights
