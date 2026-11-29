# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Install, update or remove PrimeTsf.dll, the Windows TSF input method
  (plan.md section 7.4). Run from an elevated PowerShell.

.DESCRIPTION
  install copies build/win-x64/stage (DLL, prime.ini, dict/, methods/,
  layouts/, licenses/) to the target directory and registers the DLL. The
  x86 DLL (build/win-x86/stage, for 32-bit programs) goes to x86\ and the
  ARM64 one (build/win-arm64/stage) replaces the x64 DLL on ARM64 Windows;
  each is used if it was built.

  A DLL that is loaded by running programs cannot be overwritten: it is
  renamed to *.old and removed by a later install once nothing uses it.
  Programs started after the install load the new DLL; sign out to be sure
  that none uses the old one.

.EXAMPLE
  scripts/tsf.ps1 install
  scripts/tsf.ps1 uninstall
#>
param(
  [Parameter(Position = 0)]
  [ValidateSet('install', 'uninstall')]
  [string]$Action = 'install',
  [string]$Target = (Join-Path $env:ProgramFiles 'PRIME')
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Registering a TSF input method needs an elevated PowerShell (Run as administrator).'
}

$regsvr = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
$regsvr32 = Join-Path $env:SystemRoot 'SysWOW64\regsvr32.exe'
$native = Join-Path $Target 'PrimeTsf.dll'
$x86 = Join-Path $Target 'x86\PrimeTsf.dll'

function Invoke-Regsvr([string]$exe, [string]$dll, [switch]$Unregister) {
  if (-not (Test-Path $dll) -or -not (Test-Path $exe)) { return }
  $argv = @('/s')
  if ($Unregister) { $argv += '/u' }
  $p = Start-Process -FilePath $exe -ArgumentList ($argv + "`"$dll`"") -Wait -PassThru
  if ($p.ExitCode -and -not $Unregister) { throw "regsvr32 $dll failed ($($p.ExitCode))" }
}

# Remove renamed DLLs that are no longer loaded.
function Remove-OldDll([string]$dir) {
  Get-ChildItem -Path $dir -Filter 'PrimeTsf.dll.*.old' -ErrorAction SilentlyContinue |
    ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
}

function Copy-Dll([string]$src, [string]$dst) {
  $dir = Split-Path -Parent $dst
  New-Item -ItemType Directory -Force $dir | Out-Null
  Remove-OldDll $dir
  if (Test-Path $dst) {
    try {
      Remove-Item $dst -Force
    } catch {
      $old = "$dst.$((Get-Date).ToString('yyyyMMddHHmmss')).old"
      Rename-Item $dst (Split-Path -Leaf $old)
      Write-Host "In use, renamed: $old"
    }
  }
  Copy-Item $src $dst
}

if ($Action -eq 'uninstall') {
  Invoke-Regsvr $regsvr $native -Unregister
  Invoke-Regsvr $regsvr32 $x86 -Unregister
  if (Test-Path $Target) {
    Get-ChildItem -Path $Target -Recurse -File | ForEach-Object {
      try { Remove-Item $_.FullName -Force } catch {
        Rename-Item $_.FullName "$($_.Name).$((Get-Date).ToString('yyyyMMddHHmmss')).old" -ErrorAction SilentlyContinue
      }
    }
    Remove-Item $Target -Recurse -Force -ErrorAction SilentlyContinue
    if (Test-Path $Target) { Write-Host "Files still in use stay in $Target until the next sign-in." }
  }
  Write-Host 'PRIME removed.'
  return
}

$stage = Join-Path $root 'build\win-x64\stage'
if (-not (Test-Path (Join-Path $stage 'PrimeTsf.dll'))) { throw "Build first: scripts/build.ps1 win-x64 ($stage)" }
$arm = $env:PROCESSOR_ARCHITECTURE -eq 'ARM64'
$nativeSrc = Join-Path $stage 'PrimeTsf.dll'
if ($arm) {
  $nativeSrc = Join-Path $root 'build\win-arm64\stage\PrimeTsf.dll'
  if (-not (Test-Path $nativeSrc)) { throw 'ARM64 Windows: build scripts/build.ps1 win-arm64 as well' }
}

# Data files (everything in the stage except the DLL).
New-Item -ItemType Directory -Force $Target | Out-Null
Get-ChildItem -Path $stage | Where-Object { $_.Name -ne 'PrimeTsf.dll' -and $_.Extension -ne '.exe' } |
  ForEach-Object { Copy-Item $_.FullName $Target -Recurse -Force }

Copy-Dll $nativeSrc $native
Invoke-Regsvr $regsvr $native
$x86Src = Join-Path $root 'build\win-x86\stage\PrimeTsf.dll'
if ((Test-Path $x86Src) -and (Test-Path $regsvr32)) {
  Copy-Dll $x86Src $x86
  Invoke-Regsvr $regsvr32 $x86
} else {
  Write-Host 'No x86 DLL (scripts/build.ps1 win-x86): 32-bit programs will not see PRIME.'
}
Write-Host "PRIME installed in $Target. Add it under Settings > Time & language > Language & region"
Write-Host '(language options > keyboards) if it is not listed, then switch with Win+Space.'
