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

  Unchanged files are skipped. A file that running programs use (the DLL
  is loaded, dictionaries are mapped) cannot be overwritten or deleted: it
  is renamed to *.old, which Windows deletes at the next restart (or a
  later install, once nothing uses it). Programs started after the install
  use the new files; programs already running keep the old ones.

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

Add-Type -Namespace PrimeSetup -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool MoveFileEx(string existing, string replacement, int flags);
'@
$stamp = (Get-Date).ToString('yyyyMMddHHmmss')
$script:inUse = 0

# Running programs keep the DLL loaded and the dictionaries mapped: such a
# file cannot be overwritten or deleted, only renamed. Delete the file, or
# rename it to *.old and have Windows delete it at the next restart.
function Remove-OrRename([string]$path) {
  try {
    Remove-Item -LiteralPath $path -Force -ErrorAction Stop
  } catch {
    $old = "$path.$stamp.old"
    Rename-Item -LiteralPath $path -NewName (Split-Path -Leaf $old) -ErrorAction Stop
    [void][PrimeSetup.Native]::MoveFileEx($old, $null, 4) # MOVEFILE_DELAY_UNTIL_REBOOT
    $script:inUse++
  }
}

# *.old files of earlier installs that nothing uses any more.
function Remove-OldFiles([string]$dir) {
  if (-not (Test-Path -LiteralPath $dir)) { return }
  Get-ChildItem -LiteralPath $dir -Recurse -File -Filter '*.old' | ForEach-Object {
    $path = $_.FullName
    Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
  }
}

# Copy src to dst unless dst is identical already.
function Install-File([string]$src, [string]$dst) {
  if (Test-Path -LiteralPath $dst) {
    if ((Get-Item -LiteralPath $src).Length -eq (Get-Item -LiteralPath $dst).Length -and
        (Get-FileHash -LiteralPath $src).Hash -eq (Get-FileHash -LiteralPath $dst).Hash) { return }
    Remove-OrRename $dst
  } else {
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
  }
  Copy-Item -LiteralPath $src -Destination $dst
}

if ($Action -eq 'uninstall') {
  Invoke-Regsvr $regsvr $native -Unregister
  Invoke-Regsvr $regsvr32 $x86 -Unregister
  if (Test-Path -LiteralPath $Target) {
    $files = @(Get-ChildItem -LiteralPath $Target -Recurse -File | ForEach-Object { $_.FullName })
    foreach ($f in $files) {
      if ($f.EndsWith('.old')) {
        Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue
        if (Test-Path -LiteralPath $f) { [void][PrimeSetup.Native]::MoveFileEx($f, $null, 4); $script:inUse++ }
      } else {
        Remove-OrRename $f
      }
    }
    Remove-Item -LiteralPath $Target -Recurse -Force -ErrorAction SilentlyContinue
    if ($script:inUse) {
      [void][PrimeSetup.Native]::MoveFileEx($Target, $null, 4)
      Write-Host "$($script:inUse) file(s) are still in use by running programs; Windows deletes them at the next restart."
    }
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

New-Item -ItemType Directory -Force $Target | Out-Null
Remove-OldFiles $Target

# Data files: everything in the stage except the DLL and executables.
$stageFull = (Resolve-Path -LiteralPath $stage).Path.TrimEnd('\')
$files = @(Get-ChildItem -LiteralPath $stageFull -Recurse -File |
  Where-Object { $_.Extension -ne '.exe' -and $_.FullName -ne (Join-Path $stageFull 'PrimeTsf.dll') } |
  ForEach-Object { $_.FullName })
foreach ($f in $files) {
  Install-File $f (Join-Path $Target $f.Substring($stageFull.Length + 1))
}

Install-File $nativeSrc $native
Invoke-Regsvr $regsvr $native
$x86Src = Join-Path $root 'build\win-x86\stage\PrimeTsf.dll'
if ((Test-Path $x86Src) -and (Test-Path $regsvr32)) {
  Install-File $x86Src $x86
  Invoke-Regsvr $regsvr32 $x86
} else {
  Write-Host 'No x86 DLL (scripts/build.ps1 win-x86): 32-bit programs will not see PRIME.'
}
if ($script:inUse) {
  Write-Host "$($script:inUse) file(s) in use were renamed to *.old: programs started from now on use the"
  Write-Host 'new files; the old ones are deleted at the next restart or install.'
}
Write-Host "PRIME installed in $Target. Add it under Settings > Time & language > Language & region"
Write-Host '(language options > keyboards) if it is not listed, then switch with Win+Space.'
