# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Fetch the upstream sources that are not git submodules into ref/:
  the EDK2 headers (MdePkg/Include) and the GNU Unifont release.

.DESCRIPTION
  The git dependencies live in deps/ as submodules
  (git submodule update --init). This script only adds what is missing,
  so an existing ref/ checkout is left alone; the Unifont files the build
  reads are checked against pinned SHA-256 hashes.

.EXAMPLE
  scripts/fetch-deps.ps1
#>
param(
  [string]$RefDir
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
if (-not $RefDir) { $RefDir = Join-Path $root 'ref' }
New-Item -ItemType Directory -Force $RefDir | Out-Null

$edk2Tag = 'edk2-stable202611'
$unifontVersion = '18.0.01'
# Files of the Unifont release used by CMakeLists.txt.
$unifontHashes = [ordered]@{
  "font/precompiled/unifont-$unifontVersion.hex"           = '2ab7801c809b76541a10b25858c1a962bdb650eee56b4c7df1f325b56e3955ee'
  "font/precompiled/unifont_upper-$unifontVersion.hex"     = '82fa5220cf8c0dc35d85f192e7fb274dcf0877b5d3fc32cade35b407b2fdf7cf'
  "font/precompiled/unifont_jp-$unifontVersion.hex"        = '5dbb03c14c141430278c6f7dd63b3608882359ad4c253caaea6fe8f29bf22db4'
  "font/precompiled/unifont-combining-$unifontVersion.txt" = 'd2372351ad05b050b7ceb41ee894961a33e6fdd6cf0201c4896aef2e55cf1bd0'
}

function Invoke-Download([string[]]$Urls, [string]$OutFile) {
  foreach ($url in $Urls) {
    for ($i = 1; $i -le 3; $i++) {
      try {
        Write-Host "Downloading $url"
        Invoke-WebRequest -Uri $url -OutFile $OutFile -UseBasicParsing
        return
      } catch {
        Write-Warning "Attempt $i failed: $($_.Exception.Message)"
        Start-Sleep -Seconds (5 * $i)
      }
    }
  }
  throw "Could not download $OutFile"
}

# EDK2: sparse, shallow checkout of the release tag (headers only).
$edk2 = Join-Path $RefDir $edk2Tag
if (Test-Path (Join-Path $edk2 'MdePkg/Include/Uefi.h')) {
  Write-Host "EDK2: $edk2 present"
} else {
  if (Test-Path $edk2) { Remove-Item -Recurse -Force $edk2 }
  git -c core.autocrlf=false clone --quiet --depth 1 --branch $edk2Tag --filter=blob:none --sparse `
    https://github.com/tianocore/edk2.git $edk2
  if ($LASTEXITCODE) { throw 'EDK2 clone failed' }
  git -C $edk2 -c core.autocrlf=false sparse-checkout set --no-cone /MdePkg/Include/ /License.txt
  if ($LASTEXITCODE) { throw 'EDK2 sparse checkout failed' }
  if (-not (Test-Path (Join-Path $edk2 'MdePkg/Include/Uefi.h'))) { throw 'EDK2: MdePkg/Include/Uefi.h missing' }
}

# Unifont: release tarball (GNU, with the Unifoundry copy as fallback).
$unifont = Join-Path $RefDir "unifont-$unifontVersion"
$missing = @($unifontHashes.Keys | Where-Object { -not (Test-Path (Join-Path $unifont $_)) })
if ($missing.Count -eq 0 -and (Test-Path (Join-Path $unifont 'OFL-1.1.txt'))) {
  Write-Host "Unifont: $unifont present"
} else {
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ("prime-unifont-" + [Guid]::NewGuid())
  New-Item -ItemType Directory $tmp | Out-Null
  try {
    $tarball = Join-Path $tmp "unifont-$unifontVersion.tar.gz"
    Invoke-Download @(
      "https://ftp.gnu.org/gnu/unifont/unifont-$unifontVersion/unifont-$unifontVersion.tar.gz",
      "https://unifoundry.com/pub/unifont/unifont-$unifontVersion/unifont-$unifontVersion.tar.gz"
    ) $tarball
    # The Windows tar (bsdtar); Git's GNU tar does not take drive letters.
    $tar = if ($IsWindows -or $env:OS -eq 'Windows_NT') { Join-Path $env:SystemRoot 'System32\tar.exe' } else { 'tar' }
    & $tar -xzf $tarball -C $tmp
    if ($LASTEXITCODE) { throw 'Unifont extraction failed' }
    if (Test-Path $unifont) { Remove-Item -Recurse -Force $unifont }
    Move-Item (Join-Path $tmp "unifont-$unifontVersion") $unifont
  } finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
  }
}
foreach ($entry in $unifontHashes.GetEnumerator()) {
  $file = Join-Path $unifont $entry.Key
  $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLowerInvariant()
  if ($hash -ne $entry.Value) { throw "Unifont: unexpected SHA-256 of $($entry.Key): $hash" }
}
Write-Host 'Unifont: hashes OK'
