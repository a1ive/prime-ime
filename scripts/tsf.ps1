# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Assemble the PRIME input method package from the build directories, and
  install or remove it with its PrimeSetup.exe (plan.md section 7.4).

.DESCRIPTION
  package puts build/win-x64/stage (PrimeTsf.dll, PrimeSetup.exe, prime.ini,
  dict/, methods/, layouts/, licenses/) into build/package/PRIME, with the
  DLL and PrimeSetup.exe of build/win-x86/stage in x86\ and of
  build/win-arm64/stage in arm64\, each if it was built. The directory is
  what a user copies to another machine (also WinPE) to run PrimeSetup.exe.

  install, list and uninstall assemble the package and run the PrimeSetup.exe for
  this Windows; it asks for administrator rights when needed. PrimeSetup
  does the work (platform/tsf/setup.c): unchanged files are skipped, files
  in use are renamed to *.old and deleted at the next restart, and the
  install records its files for uninstall.

.EXAMPLE
  scripts/tsf.ps1 install
  scripts/tsf.ps1 install -Methods pinyin,japanese
  scripts/tsf.ps1 install -Add wubi86
  scripts/tsf.ps1 list
  scripts/tsf.ps1 uninstall -Methods japanese
  scripts/tsf.ps1 uninstall
  scripts/tsf.ps1 package -Out D:\PRIME
#>
param(
  [Parameter(Position = 0)]
  [ValidateSet('install', 'uninstall', 'list', 'package')]
  [string]$Action = 'install',
  # Install directory (default: PrimeSetup's, %ProgramFiles%\PRIME).
  [string]$Target,
  # Package directory (must be new or empty when specified).
  [string]$Out,
  [ValidateNotNullOrEmpty()]
  [string[]]$Methods,
  [ValidateNotNullOrEmpty()]
  [string[]]$Add
)

$ErrorActionPreference = 'Stop'
$setupArgs = @($Action)
if ($Methods -or $Add) {
  if (($Methods -and $Add) -or ($Add -and $Action -ne 'install') -or
      ($Action -notin 'install', 'uninstall')) {
    throw 'Use -Methods with install/uninstall, or -Add with install.'
  }
  $ids = if ($Methods) { $Methods -join ',' } else { $Add -join ',' }
  if ($ids -cnotmatch '\A[A-Za-z0-9_-]+(,[A-Za-z0-9_-]+)*\z') {
    throw 'Use comma-separated method IDs.'
  }
  $setupArgs += if ($Methods) { "--methods=$ids" } else { "--add=$ids" }
}
$root = Split-Path -Parent $PSScriptRoot
$customOut = [bool]$Out
if (-not $Out) { $Out = Join-Path $root 'build\package\PRIME' }
$Out = [IO.Path]::GetFullPath($Out)

$stage = Join-Path $root 'build\win-x64\stage'
foreach ($f in 'PrimeTsf.dll', 'PrimeSetup.exe', 'prime.ini') {
  if (-not (Test-Path (Join-Path $stage $f))) { throw "Build first: scripts/build.ps1 win-x64 ($stage\$f missing)" }
}

# The default directory is build output. An explicit destination must be empty.
if (Test-Path -LiteralPath $Out) {
  if ($customOut) {
    $item = Get-Item -LiteralPath $Out -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-ChildItem -LiteralPath $Out -Force | Select-Object -First 1)) {
      throw "Package output must be a new or empty directory: $Out"
    }
  } else {
    Remove-Item -LiteralPath $Out -Recurse -Force
  }
}
New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item -Path (Join-Path $stage '*') -Destination $Out -Recurse
foreach ($arch in 'x86', 'arm64') {
  $src = Join-Path $root "build\win-$arch\stage"
  if (-not (Test-Path (Join-Path $src 'PrimeTsf.dll'))) {
    Write-Host "No $arch DLL (scripts/build.ps1 win-$arch): the package has none."
    continue
  }
  $dst = Join-Path $Out $arch
  New-Item -ItemType Directory -Force $dst | Out-Null
  foreach ($f in 'PrimeTsf.dll', 'PrimeSetup.exe') {
    if (Test-Path (Join-Path $src $f)) { Copy-Item (Join-Path $src $f) $dst }
  }
}
Write-Host "Package: $Out"
if ($Action -eq 'package') { return }

# The native PrimeSetup.exe when there is one (64-bit WinPE runs no 32-bit
# programs); PrimeSetup finds the native architecture itself.
$machine = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }
$setup = switch ($machine) {
  'ARM64' { Join-Path $Out 'arm64\PrimeSetup.exe' }
  'x86' { Join-Path $Out 'x86\PrimeSetup.exe' }
  default { Join-Path $Out 'PrimeSetup.exe' }
}
if (-not (Test-Path $setup)) { $setup = Join-Path $Out 'PrimeSetup.exe' }

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -or
    ($env:PRIME_SETUP_TEST -and $env:__COMPAT_LAYER -eq 'RunAsInvoker')) {
  if ($Target) { $setupArgs += [IO.Path]::GetFullPath($Target) }
  & $setup @setupArgs
  $code = $LASTEXITCODE
} else {
  # PrimeSetup asks for elevation and keeps its window open until a key press.
  $argv = $setupArgs -join ' '
  if ($Target) { $argv += " `"$([IO.Path]::GetFullPath($Target))`"" }
  $p = Start-Process -FilePath $setup -ArgumentList $argv -Verb RunAs -Wait -PassThru
  $code = $p.ExitCode
}
if ($code) { throw "PrimeSetup $Action failed ($code)" }
