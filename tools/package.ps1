#Requires -Version 5.1
<#
.SYNOPSIS
  Packages a release build (build.cmd release) into dist\.

.DESCRIPTION
  dist\TrayTray-<version>-win-x64.zip          traytray.exe, traytray_shell.dll, settings\, symbols\, docs
  dist\TrayTray-<version>-win-x64-symbols.zip  PDBs for crash analysis
  dist\SHA256SUMS.txt
#>
[CmdletBinding()]
param(
  [string]$OutDir
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$root = (Resolve-Path "$PSScriptRoot\..").Path
$bin = Join-Path $root 'build\bin'
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }
$version = (Get-Content (Join-Path $root 'VERSION') -TotalCount 1).Trim()
$name = "TrayTray-$version-win-x64"

$required = @('traytray.exe', 'traytray_shell.dll', 'settings\TrayTray.Settings.exe', 'settings\TrayTray.Settings.pri')
foreach ($f in $required) {
  if (-not (Test-Path (Join-Path $bin $f))) { throw "Missing build\bin\$f. Run build.cmd release first." }
}
foreach ($f in 'traytray.exe', 'traytray_shell.dll', 'settings\TrayTray.Settings.exe') {
  $pv = (Get-Item (Join-Path $bin $f)).VersionInfo.ProductVersion
  if ($pv -notlike "$version+*") { throw "$f has product version '$pv', expected $version+<build>. Rebuild." }
}

$stage = Join-Path ([IO.Path]::GetTempPath()) "traytray-package-$PID"
$app = Join-Path $stage $name
$sym = Join-Path $stage "$name-symbols"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $app, $sym | Out-Null

try {
  Copy-Item (Join-Path $bin 'traytray.exe'), (Join-Path $bin 'traytray_shell.dll') $app
  Copy-Item (Join-Path $bin 'settings') $app -Recurse
  Get-ChildItem (Join-Path $app 'settings') -Recurse -File -Include *.pdb | Remove-Item

  $symbols = Join-Path $root 'symbols'
  if (Test-Path $symbols) {
    New-Item -ItemType Directory (Join-Path $app 'symbols') | Out-Null
    Copy-Item (Join-Path $symbols '*.sym') (Join-Path $app 'symbols')
  }
  foreach ($doc in 'README.md', 'CHANGELOG.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md') {
    $p = Join-Path $root $doc
    if (Test-Path $p) { Copy-Item $p $app }
  }

  $pdbs = @(
    (Join-Path $bin 'traytray.pdb'),
    (Join-Path $root 'build\obj\shellhook\traytray_shell.pdb')
  )
  $pdbs += Get-ChildItem (Join-Path $root 'src\settings\TrayTray.Settings\bin\x64\Release') -Recurse -Filter 'TrayTray.Settings.pdb' -ErrorAction SilentlyContinue |
    Where-Object { $_.Directory.Name -eq 'native' } | Select-Object -First 1 -ExpandProperty FullName
  foreach ($p in $pdbs) {
    if (-not (Test-Path $p)) { throw "Missing symbol file $p" }
    Copy-Item $p $sym
  }

  if (Test-Path $OutDir) { Remove-Item $OutDir -Recurse -Force }
  New-Item -ItemType Directory $OutDir | Out-Null
  $zips = @(
    @{ Dir = $app; Zip = Join-Path $OutDir "$name.zip" },
    @{ Dir = $sym; Zip = Join-Path $OutDir "$name-symbols.zip" }
  )
  foreach ($z in $zips) {
    # Explicit entries: Windows PowerShell's CreateFromDirectory writes '\' separators.
    $archive = [IO.Compression.ZipFile]::Open($z.Zip, [IO.Compression.ZipArchiveMode]::Create)
    try {
      Get-ChildItem $z.Dir -Recurse -File | Sort-Object FullName | ForEach-Object {
        $entry = $_.FullName.Substring($z.Dir.Length + 1).Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $_.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
      }
    }
    finally { $archive.Dispose() }
  }

  $sums = foreach ($z in $zips) {
    $hash = (Get-FileHash $z.Zip -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  $(Split-Path $z.Zip -Leaf)"
  }
  [IO.File]::WriteAllText((Join-Path $OutDir 'SHA256SUMS.txt'), (($sums -join "`n") + "`n"))

  $fileCount = (Get-ChildItem $app -Recurse -File).Count
  Write-Host "Packaged $name ($fileCount files)"
  Get-ChildItem $OutDir | ForEach-Object { Write-Host ("  {0,-45} {1,8:N1} MB" -f $_.Name, ($_.Length / 1MB)) }
}
finally {
  Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
}
