<#
.SYNOPSIS
  Applies the Veyra-NRVideo-MF overlay to the OFFICIAL Veyra 2.2.7 portable ZIP it was made for (NVIDIA or AMD: see OVERLAY-MANIFEST.json).
.DESCRIPTION
  This fork does not redistribute upstream or third-party runtimes. You supply the
  official ZIP from https://github.com/Likely7/Veyra-NRVideo/releases/tag/v2.2.7 ;
  its SHA-256 is verified, extracted to a NEW folder, then only the fork files listed in
  OVERLAY-MANIFEST.json are replaced after their hashes are verified.
  This fork build announces its own new Releases; in-app installing is disabled.
#>
param(
  [Parameter(Mandatory=$true)][string]$OfficialZip,
  [Parameter(Mandatory=$true)][string]$Destination
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$manifest = Get-Content -LiteralPath (Join-Path $here 'OVERLAY-MANIFEST.json') -Raw | ConvertFrom-Json
function Hash($p) {
  $stream = [IO.File]::OpenRead($p)
  try { $sha = [Security.Cryptography.SHA256]::Create(); try { ([BitConverter]::ToString($sha.ComputeHash($stream)) -replace '-','').ToLowerInvariant() } finally { $sha.Dispose() } }
  finally { $stream.Dispose() }
}
if (-not (Test-Path -LiteralPath $OfficialZip -PathType Leaf)) { throw "Official ZIP not found: $OfficialZip" }
if ((Hash $OfficialZip) -ne $manifest.baseArchiveSha256) { throw "Official ZIP SHA-256 does not match $($manifest.baseArchiveName). Download it again from the official release." }
if (Test-Path -LiteralPath $Destination) { throw "Destination already exists; choose a new folder: $Destination" }
foreach ($f in $manifest.files) {
  $src = Join-Path $here ("files\" + ($f.path -replace '/','\'))
  if (-not (Test-Path -LiteralPath $src -PathType Leaf) -or (Hash $src) -ne $f.sha256) { throw "Overlay file is missing or damaged: $($f.path)" }
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('veyra-mf-' + [guid]::NewGuid().ToString('N'))
try {
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  [IO.Compression.ZipFile]::ExtractToDirectory($OfficialZip, $tmp)
  $root = Join-Path $tmp $manifest.baseRootFolder
  if (-not (Test-Path -LiteralPath (Join-Path $root 'Veyra.exe'))) { throw 'Unexpected ZIP layout.' }
  foreach ($f in $manifest.files) {
    $target = Join-Path $root ($f.path -replace '/','\')
    if ($f.replaces) {
      if (-not (Test-Path -LiteralPath $target -PathType Leaf) -or (Hash $target) -ne $f.replaces) { throw "Official file differs from expected: $($f.path)" }
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath (Join-Path $here ("files\" + ($f.path -replace '/','\'))) -Destination $target -Force
    if ((Hash $target) -ne $f.sha256) { throw "Copy verification failed: $($f.path)" }
  }
  Copy-Item -LiteralPath (Join-Path $here 'FORK-NOTICE.md') -Destination (Join-Path $root 'FORK-NOTICE.md')
  Copy-Item -LiteralPath (Join-Path $here 'OVERLAY-MANIFEST.json') -Destination (Join-Path $root 'OVERLAY-MANIFEST.json')
  Move-Item -LiteralPath $root -Destination $Destination
  Write-Host "Done. Start Veyra with: $Destination\Veyra.exe"
} finally {
  if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
}
