# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
  Fetch the upstream sources that are not git submodules into ref/:
  the EDK2 headers (MdePkg/Include), the GNU Unifont release, the YY-Thunks
  import libraries (PrimeTsf.dll on Windows 7) and, with -NotoCJK, the Noto
  Sans CJK Super OTC (plan.md §9.2).

.DESCRIPTION
  The git dependencies live in deps/ as submodules
  (git submodule update --init). This script only adds what is missing,
  so an existing ref/ checkout is left alone; the Unifont and Noto files
  the build reads are checked against pinned SHA-256 hashes.

  The Noto Sans CJK font (117 MB) is optional: without ref/NotoSansCJK.ttc
  the build stages Unifont only, and the applications fall back to it.

  -WindowsOnly fetches only what the win-* presets need (YY-Thunks).

.EXAMPLE
  scripts/fetch-deps.ps1 -NotoCJK
#>
param(
  [string]$RefDir,
  [switch]$NotoCJK,
  [switch]$WindowsOnly
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
if (-not $RefDir) { $RefDir = Join-Path $root 'ref' }
New-Item -ItemType Directory -Force $RefDir | Out-Null

$edk2Tag = 'edk2-stable202611'
$unifontVersion = '18.0.01'
# Noto Sans CJK Super OTC (CMakeLists.txt PRIME_NOTO_CJK_FONT) and its license.
$notoTag = 'Sans2.004'
$notoFontHash = '063cdb343dc88ecb20d4b3dfa047327441af7f7f327dcd5be56812521c83f554'
$notoLicenseHash = '6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2'
# Files of the Unifont release used by CMakeLists.txt.
$unifontHashes = [ordered]@{
  "font/precompiled/unifont-$unifontVersion.hex"           = '2ab7801c809b76541a10b25858c1a962bdb650eee56b4c7df1f325b56e3955ee'
  "font/precompiled/unifont_upper-$unifontVersion.hex"     = '82fa5220cf8c0dc35d85f192e7fb274dcf0877b5d3fc32cade35b407b2fdf7cf'
  "font/precompiled/unifont_jp-$unifontVersion.hex"        = '5dbb03c14c141430278c6f7dd63b3608882359ad4c253caaea6fe8f29bf22db4'
  "font/precompiled/unifont-combining-$unifontVersion.txt" = 'd2372351ad05b050b7ceb41ee894961a33e6fdd6cf0201c4896aef2e55cf1bd0'
}
# YY-Thunks (platform/tsf/CMakeLists.txt PRIME_YY_THUNKS_DIR): the Lib
# package (lld-link) of the release. Kept: the Windows 7 import libraries
# without the umbrella ones (OneCore, mincore, ...: 90 MB per architecture)
# and the Windows 7 export lists (tools/check_win7_imports.py).
$yyVersion = '1.2.3'
$yyHash = '8d2417cea1914a678f766c73fd458bb85dfd6057878f8d1d87ddcfc370a42ef9'
$yyKeep = '^(LICENSE|ThunksList\.md|Config/(x86|x64)/6\.1\.7600\.txt|Lib/6\.1\.7600\.0/(x86|x64)/(?!(OneCore|mincore|WindowsApp|windowscoreheadless))[^/]+\.lib)$'
# Present when these are (the rest comes from the same archive).
$yyFiles = @('LICENSE') + @(foreach ($arch in 'x86', 'x64') {
  "Config/$arch/6.1.7600.txt"
  "Lib/6.1.7600.0/$arch/kernel32.Lib"
  "Lib/6.1.7600.0/$arch/runtimeobject.lib"
})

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

# YY-Thunks: the selected files of the release zip (checked against the
# digest GitHub lists for the asset).
$yy = Join-Path $RefDir "YY-Thunks-$yyVersion"
$missing = @($yyFiles | Where-Object { -not (Test-Path (Join-Path $yy $_)) })
if ($missing.Count -eq 0) {
  Write-Host "YY-Thunks: $yy present"
} else {
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ("prime-yy-thunks-" + [Guid]::NewGuid())
  New-Item -ItemType Directory $tmp | Out-Null
  try {
    $zip = Join-Path $tmp 'YY-Thunks-Lib.zip'
    Invoke-Download @("https://github.com/Chuyu-Team/YY-Thunks/releases/download/v$yyVersion/YY-Thunks-Lib.zip") $zip
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash.ToLowerInvariant()
    if ($hash -ne $yyHash) { throw "YY-Thunks: unexpected SHA-256 of YY-Thunks-Lib.zip: $hash" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
      $out = Join-Path $tmp 'out'
      foreach ($entry in $archive.Entries) {
        if ($entry.FullName -notmatch $yyKeep) { continue }  # case-insensitive
        $dest = Join-Path $out $entry.FullName
        New-Item -ItemType Directory -Force (Split-Path -Parent $dest) | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest)
      }
      foreach ($name in $yyFiles) {
        if (-not (Test-Path (Join-Path $out $name))) { throw "YY-Thunks: $name missing from the archive" }
      }
    } finally {
      $archive.Dispose()
    }
    if (Test-Path $yy) { Remove-Item -Recurse -Force $yy }
    Move-Item $out $yy
  } finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
  }
}
if ($WindowsOnly) { return }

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

function Test-Hash([string]$File, [string]$Expected, [string]$What) {
  $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $File).Hash.ToLowerInvariant()
  if ($hash -ne $Expected) { throw "${What}: unexpected SHA-256 of ${File}: $hash" }
}

# Noto Sans CJK: the Super OTC of the release (one file, every region and
# weight) and the license from the same tag. The license is small and always
# fetched; the font only with -NotoCJK (or checked when already present).
$notoLicense = Join-Path $RefDir 'NotoSansCJK-LICENSE.txt'
if (-not (Test-Path $notoLicense)) {
  Invoke-Download @("https://raw.githubusercontent.com/notofonts/noto-cjk/$notoTag/LICENSE") $notoLicense
}
Test-Hash $notoLicense $notoLicenseHash 'Noto Sans CJK'
$notoFont = Join-Path $RefDir 'NotoSansCJK.ttc'
if (-not (Test-Path $notoFont) -and $NotoCJK) {
  $tmp = Join-Path ([IO.Path]::GetTempPath()) ("prime-noto-" + [Guid]::NewGuid())
  New-Item -ItemType Directory $tmp | Out-Null
  try {
    $zip = Join-Path $tmp 'NotoSansCJK.ttc.zip'
    Invoke-Download @("https://github.com/notofonts/noto-cjk/releases/download/$notoTag/00_NotoSansCJK.ttc.zip") $zip
    Expand-Archive -LiteralPath $zip -DestinationPath $tmp
    $ttc = Get-ChildItem -LiteralPath $tmp -Recurse -Filter 'NotoSansCJK.ttc' | Select-Object -First 1
    if (-not $ttc) { throw 'Noto Sans CJK: NotoSansCJK.ttc missing from the archive' }
    Test-Hash $ttc.FullName $notoFontHash 'Noto Sans CJK'
    Move-Item $ttc.FullName $notoFont
  } finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
  }
}
if (Test-Path $notoFont) {
  Test-Hash $notoFont $notoFontHash 'Noto Sans CJK'
  Write-Host 'Noto Sans CJK: hash OK'
} else {
  Write-Host 'Noto Sans CJK: not fetched (scripts/fetch-deps.ps1 -NotoCJK); the build stages Unifont only'
}
