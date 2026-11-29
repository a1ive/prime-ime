# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Configure and build PRIME with the LLVM, CMake and Ninja bundled with
  Visual Studio (or whatever is already on PATH).

.EXAMPLE
  scripts/build.ps1 uefi-x64          # build EFI images
  scripts/build.ps1 uefi-x64 -Deploy  # ... and copy them to qemu/uefi/EFI/PRIME
  scripts/build.ps1 sdl -Test         # desktop build + unit tests
  scripts/build.ps1 win-x64           # PrimeTsf.dll + data (also win-x86, win-arm64)
#>
param(
  [Parameter(Position = 0)]
  [ValidateSet('uefi-x64', 'uefi-aa64', 'sdl', 'win-x64', 'win-x86', 'win-arm64')]
  [string]$Preset = 'uefi-x64',
  [switch]$Deploy,
  [switch]$Test,
  [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Add-ToolPath {
  if ((Get-Command clang -ErrorAction SilentlyContinue) -and
      (Get-Command cmake -ErrorAction SilentlyContinue) -and
      (Get-Command ninja -ErrorAction SilentlyContinue)) { return }

  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (-not (Test-Path $vswhere)) { throw 'clang/cmake/ninja not on PATH and vswhere.exe not found' }
  $vs = & $vswhere -latest -prerelease -products * -property installationPath
  if (-not $vs) { throw 'No Visual Studio installation found' }

  $dirs = @(
    (Join-Path $vs 'VC\Tools\Llvm\x64\bin'),
    (Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'),
    (Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja')
  )
  foreach ($d in $dirs) {
    if (-not (Test-Path $d)) { throw "Missing $d (install the VS 'C++ Clang tools' and 'CMake' components)" }
  }
  $env:PATH = ($dirs -join ';') + ';' + $env:PATH
}

Add-ToolPath
Push-Location $root
try {
  if ($Clean) { Remove-Item -Recurse -Force "build/$Preset" -ErrorAction SilentlyContinue }
  cmake --preset $Preset
  if ($LASTEXITCODE) { throw 'configure failed' }
  cmake --build --preset $Preset
  if ($LASTEXITCODE) { throw 'build failed' }
  if ($Deploy) {
    if ($Preset -notlike 'uefi-*') { throw '-Deploy applies to the UEFI presets' }
    cmake --build --preset $Preset --target deploy
    if ($LASTEXITCODE) { throw 'deploy failed' }
  }
  if ($Test) {
    ctest --preset $Preset
    if ($LASTEXITCODE) { throw 'tests failed' }
  }
} finally {
  Pop-Location
}
