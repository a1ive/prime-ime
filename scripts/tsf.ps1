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
  is renamed to *.old for Windows to delete at the next restart. The
  install records its files for uninstall. Programs started after the install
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

# Restrict operations to ordinary files within the install tree.
$Target = [IO.Path]::GetFullPath($Target)
$manifest = Join-Path $Target '.prime-tsf-files'
function Assert-OrdinaryPath([string]$path) {
  $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
  if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw "PRIME cannot use a junction or symbolic link: $path"
  }
}
Assert-OrdinaryPath $Target
Assert-OrdinaryPath $manifest

$stage = Join-Path $root 'build\win-x64\stage'
function Get-StagedFiles {
  if (-not (Test-Path -LiteralPath $stage -PathType Container)) { return }
  $stageFull = (Resolve-Path -LiteralPath $stage).Path.TrimEnd('\')
  Get-ChildItem -LiteralPath $stageFull -Recurse -File |
    Where-Object { $_.Extension -ne '.exe' } |
    ForEach-Object { $_.FullName.Substring($stageFull.Length + 1) }
}

function Get-InstallPath([string]$relative) {
  # An entry must be one of PRIME's package paths with no traversal.
  if ($relative -notmatch '^(PrimeTsf\.dll|prime\.ini|notepad\.ini|x86\\PrimeTsf\.dll|(dict|fonts|layouts|licenses|methods)\\[a-z0-9_][a-z0-9_.-]*\.(dict|bin|ini|txt))$') {
    throw "Invalid PRIME install manifest entry: $relative"
  }
  $path = Join-Path $Target $relative
  Assert-OrdinaryPath (Split-Path -Parent $path)
  Assert-OrdinaryPath $path
  $path
}

function Test-RegisteredDll([string]$path, [Microsoft.Win32.RegistryView]$view) {
  $classes = [Microsoft.Win32.RegistryKey]::OpenBaseKey('ClassesRoot', $view)
  try {
    # kClsid in platform/tsf/dll.cpp.
    $server = $classes.OpenSubKey('CLSID\{D7582517-4891-442E-80CA-28DF84AE9F3B}\InprocServer32')
    if (-not $server) { return $false }
    try { return $server.GetValue('') -eq $path }
    finally { $server.Dispose() }
  } finally { $classes.Dispose() }
}

$owned = @{}
if (Test-Path -LiteralPath $manifest -PathType Leaf) {
  foreach ($relative in Get-Content -LiteralPath $manifest) {
    $owned[$relative] = Get-InstallPath $relative
  }
} else {
  # Legacy installs have no manifest. Adopt registered DLLs and files that match the package.
  $legacyFiles = @(Get-StagedFiles) + @('PrimeTsf.dll', 'x86\PrimeTsf.dll') | Sort-Object -Unique
  foreach ($relative in $legacyFiles) {
    $path = Get-InstallPath $relative
    $src = if ($relative -eq 'x86\PrimeTsf.dll') {
      Join-Path $root 'build\win-x86\stage\PrimeTsf.dll'
    } elseif ($relative -eq 'PrimeTsf.dll' -and $env:PROCESSOR_ARCHITECTURE -eq 'ARM64') {
      Join-Path $root 'build\win-arm64\stage\PrimeTsf.dll'
    } else {
      Join-Path $stage $relative
    }
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { continue }
    $registered = if ($relative -eq 'PrimeTsf.dll') {
      Test-RegisteredDll $path Default
    } elseif ($relative -eq 'x86\PrimeTsf.dll') {
      Test-RegisteredDll $path Registry32
    } else { $false }
    if ($registered -or ((Test-Path -LiteralPath $src -PathType Leaf) -and
        (Get-FileHash -LiteralPath $src).Hash -eq (Get-FileHash -LiteralPath $path).Hash)) {
      $owned[$relative] = $path
    }
  }
}

$regsvr = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
$regsvr32 = Join-Path $env:SystemRoot 'SysWOW64\regsvr32.exe'
$native = Join-Path $Target 'PrimeTsf.dll'
$x86 = Join-Path $Target 'x86\PrimeTsf.dll'

function Invoke-Regsvr([string]$exe, [string]$dll, [switch]$Unregister) {
  if (-not (Test-Path -LiteralPath $dll -PathType Leaf) -or -not (Test-Path -LiteralPath $exe)) { return }
  $argv = @('/s')
  if ($Unregister) { $argv += '/u' }
  $p = Start-Process -FilePath $exe -ArgumentList ($argv + "`"$dll`"") -Wait -PassThru -WindowStyle Hidden
  if ($p.ExitCode -and -not $Unregister) { throw "regsvr32 $dll failed ($($p.ExitCode))" }
}

Add-Type -Namespace PrimeSetup -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool MoveFileEx(string existing, string replacement, int flags);
'@
$stamp = (Get-Date).ToString('yyyyMMddHHmmss') + '-' + [guid]::NewGuid().ToString('N')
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
    if ([PrimeSetup.Native]::MoveFileEx($old, $null, 4)) { # MOVEFILE_DELAY_UNTIL_REBOOT
      $script:inUse++
    } else {
      Write-Warning "Could not schedule deletion of $old"
    }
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
  if ($owned.ContainsKey('PrimeTsf.dll')) { Invoke-Regsvr $regsvr $native -Unregister }
  if ($owned.ContainsKey('x86\PrimeTsf.dll')) { Invoke-Regsvr $regsvr32 $x86 -Unregister }
  foreach ($f in $owned.Values) {
    if (Test-Path -LiteralPath $f -PathType Leaf) { Remove-OrRename $f }
  }
  if (Test-Path -LiteralPath $manifest -PathType Leaf) {
    Remove-Item -LiteralPath $manifest -Force
  }
  if ($owned.Count) {
    $dirs = $owned.Values | ForEach-Object { Split-Path -Parent $_ } | Sort-Object -Unique -Descending
    foreach ($dir in @($dirs) + @($Target)) {
      try { [IO.Directory]::Delete($dir, $false) } catch [IO.IOException] {}
    }
  }
  if ($script:inUse) {
    Write-Host "$($script:inUse) file(s) are still in use by running programs; Windows deletes them at the next restart."
  }
  if ($owned.Count) { Write-Host 'PRIME package files removed.' }
  else { Write-Host 'No tracked or matching PRIME package files found.' }
  return
}

if (-not (Test-Path (Join-Path $stage 'PrimeTsf.dll'))) { throw "Build first: scripts/build.ps1 win-x64 ($stage)" }
$arm = $env:PROCESSOR_ARCHITECTURE -eq 'ARM64'
$nativeSrc = Join-Path $stage 'PrimeTsf.dll'
if ($arm) {
  $nativeSrc = Join-Path $root 'build\win-arm64\stage\PrimeTsf.dll'
  if (-not (Test-Path $nativeSrc)) { throw 'ARM64 Windows: build scripts/build.ps1 win-arm64 as well' }
}

New-Item -ItemType Directory -Force $Target | Out-Null
# Record each file before copying it so that a partial install can be removed.
function Install-TrackedFile([string]$src, [string]$relative) {
  $dst = Get-InstallPath $relative
  if (-not $owned.ContainsKey($relative)) {
    Add-Content -LiteralPath $manifest -Value $relative -Encoding ascii
    $owned[$relative] = $dst
  }
  Install-File $src $dst
}
if (-not (Test-Path -LiteralPath $manifest)) {
  [IO.File]::WriteAllLines($manifest, [string[]]@($owned.Keys))
}
foreach ($relative in Get-StagedFiles) {
  if ($relative -ne 'PrimeTsf.dll') {
    Install-TrackedFile (Join-Path $stage $relative) $relative
  }
}

Install-TrackedFile $nativeSrc 'PrimeTsf.dll'
Invoke-Regsvr $regsvr $native
$x86Src = Join-Path $root 'build\win-x86\stage\PrimeTsf.dll'
if ((Test-Path $x86Src) -and (Test-Path $regsvr32)) {
  Install-TrackedFile $x86Src 'x86\PrimeTsf.dll'
  Invoke-Regsvr $regsvr32 $x86
} else {
  Write-Host 'No x86 DLL (scripts/build.ps1 win-x86): 32-bit programs will not see PRIME.'
}
if ($script:inUse) {
  Write-Host "$($script:inUse) file(s) in use were renamed to *.old: programs started from now on use the"
  Write-Host 'new files; Windows deletes the old ones at the next restart.'
}
Write-Host "PRIME installed in $Target. Add it under Settings > Time & language > Language & region"
Write-Host '(language options > keyboards) if it is not listed, then switch with Win+Space.'
