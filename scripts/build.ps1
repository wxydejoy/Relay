param(
  [ValidateSet("Release","Debug","RelWithDebInfo","MinSizeRel")]
  [string]$Config = "Release",

  # Default to the QtCreator Qt6 MinGW build dir you already have.
  [string]$BuildDir = "build/Desktop_Qt_6_8_0_MinGW_64_bit-Release",

  [switch]$Clean,
  [switch]$Configure,
  [switch]$Build
)

$ErrorActionPreference = "Stop"

# BuildDir 按仓库根目录解析，避免在其它目录调用脚本时把配置/编译跑到别处
$Root = Split-Path $PSScriptRoot -Parent
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) {
  $BuildDir = Join-Path $Root $BuildDir
}

function Remove-CMakeCache([string]$dir) {
  if (-not (Test-Path $dir)) { return }

  $paths = @(
    (Join-Path $dir "CMakeCache.txt"),
    (Join-Path $dir "CMakeCache.txt.prev"),
    (Join-Path $dir "cmake_install.cmake"),
    (Join-Path $dir "build.ninja"),
    (Join-Path $dir ".ninja_deps"),
    (Join-Path $dir ".ninja_log"),
    (Join-Path $dir "CMakeFiles"),
    (Join-Path $dir "Relay_autogen"),
    (Join-Path $dir "Testing")
  )

  foreach ($p in $paths) {
    if (Test-Path $p) {
      Remove-Item -Force -Recurse $p
    }
  }
}

if ($Clean) {
  Remove-CMakeCache $BuildDir
}

# Default behavior: if user didn't specify, do configure+build.
$doConfigure = $Configure -or (-not $Configure -and -not $Build)
$doBuild = $Build -or (-not $Configure -and -not $Build)

if ($doConfigure) {
  if (-not (Test-Path $BuildDir)) { New-Item -ItemType Directory -Path $BuildDir | Out-Null }
  Push-Location $BuildDir
  try {
    cmake -S ..\.. -B .
  } finally {
    Pop-Location
  }
}

if ($doBuild) {
  cmake --build $BuildDir --config $Config

  $exe = Join-Path $BuildDir "Relay.exe"
  if (Test-Path $exe) {
    $windeployqt = "C:\Qt\6.8.0\mingw_64\bin\windeployqt.exe"
    if (Test-Path $windeployqt) {
      # windeployqt 在缺少 dxcompiler/dxil 时会往 stderr 打警告；
      # ErrorActionPreference=Stop 会把它当致命错误中断脚本，这里临时放宽。
      $savedEap = $ErrorActionPreference
      $ErrorActionPreference = "Continue"
      & $windeployqt --no-translations --no-system-d3d-compiler --no-opengl-sw $exe
      $ErrorActionPreference = $savedEap
      Write-Host "Deployed Qt runtime to $BuildDir"
    } else {
      Write-Warning "windeployqt not found; copy Qt DLLs manually before running."
    }
  }
}

