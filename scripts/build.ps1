# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Configure and build PRIME with the LLVM, CMake and Ninja bundled with
  Visual Studio (preferred over other copies on PATH; without Visual
  Studio, the ones on PATH).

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
  # Prefer the LLVM bundled with Visual Studio even when another clang is on
  # PATH: the MSVC STL headers (<new> in the TSF DLL) reject clang releases
  # older than the one shipped with the same Visual Studio (STL1000).
  $vs = $null
  if (${env:ProgramFiles(x86)}) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
      $vs = & $vswhere -latest -prerelease -products * `
        -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath
    }
  }
  if ($vs) {
    $dirs = @(
      (Join-Path $vs 'VC\Tools\Llvm\x64\bin'),
      (Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'),
      (Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja')
    ) | Where-Object { Test-Path $_ }
    $env:PATH = ($dirs -join ';') + ';' + $env:PATH
  }
  foreach ($tool in 'clang', 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
      throw "$tool not found (install the VS 'C++ Clang tools' and 'CMake' components, or put it on PATH)"
    }
  }
  Write-Host "clang: $((Get-Command clang).Source)"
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
