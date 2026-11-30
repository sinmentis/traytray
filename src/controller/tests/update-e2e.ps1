#Requires -Version 5.1
<#
.SYNOPSIS
  End-to-end test of the one-click updater against a local release feed. Dev/test only.

.DESCRIPTION
  Uses build\bin from `build.cmd` (controller, shell DLL and settings app). Stops a running TrayTray (it is started
  again at the end) and sets the emergency sentinel for the duration so no shell hooks load. Each scenario installs
  build\bin into a temporary directory, serves a newer release from 127.0.0.1 via TRAYTRAY_UPDATE_FEED and drives the
  controller over IPC with checkUpdate / installUpdate:
    success   files are replaced, the new version runs, no *.tt-old or staging files are left
    checksum  SHA256SUMS does not match: nothing changes, the controller keeps running and still offers the update
    rollback  the new traytray.exe exits at startup: the old files come back and the old version runs again
    helper, helper-rollback   the same through the --update-swap helper used for installs that need administrator
              rights (run unelevated via TRAYTRAY_UPDATE_TEST_HELPER=1); the UAC prompt itself needs manual testing.
  success and helper also check that an unrelated program running from the install folder is left alone.

.EXAMPLE
  powershell -File src\controller\tests\update-e2e.ps1
#>
[CmdletBinding()]
param(
  [ValidateSet('success', 'checksum', 'rollback', 'helper', 'helper-rollback')]
  [string[]]$Scenario = @('success', 'checksum', 'rollback', 'helper', 'helper-rollback'),
  [switch]$KeepTemp
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$bin = Join-Path $root 'build\bin'
foreach ($f in 'traytray.exe', 'traytray_shell.dll', 'settings\TrayTray.Settings.exe') {
  if (-not (Test-Path (Join-Path $bin $f))) { throw "Missing build\bin\$f. Run build.cmd first." }
}
$version = (Get-Content (Join-Path $root 'VERSION') -TotalCount 1).Trim()
$data = Join-Path $env:LOCALAPPDATA 'TrayTray'
$updateDir = Join-Path $data 'update'
$sentinel = Join-Path $data 'disable'
$work = Join-Path ([IO.Path]::GetTempPath()) "traytray-update-e2e-$PID"
$pipeName = "TrayTray.Control.$((Get-Process -Id $PID).SessionId)"
$failures = 0

# A newer version string of the same length, so it can be patched into the version resource in place.
function Get-NextVersion([string]$v) {
  $p = $v.Split('.') | ForEach-Object { [int]$_ }
  foreach ($c in "$($p[0]).$($p[1]).$($p[2] + 1)", "$($p[0]).$($p[1] + 1).0", "$($p[0] + 1).0.0") {
    if ($c.Length -eq $v.Length) { return $c }
  }
  throw "cannot derive a newer version of $v with the same length"
}
$newVersion = Get-NextVersion $version

Add-Type -TypeDefinition @'
public static class TtBytes {
  public static int Replace(byte[] data, byte[] from, byte[] to) {
    int n = 0;
    for (int i = 0; i + from.Length <= data.Length; i++) {
      int j = 0;
      while (j < from.Length && data[i + j] == from[j]) j++;
      if (j == from.Length) { System.Array.Copy(to, 0, data, i, to.Length); n++; i += from.Length - 1; }
    }
    return n;
  }
}
'@

function Set-ProductVersion([string]$path, [string]$from, [string]$to) {
  $bytes = [IO.File]::ReadAllBytes($path)
  $n = [TtBytes]::Replace($bytes, [Text.Encoding]::Unicode.GetBytes("$from+"), [Text.Encoding]::Unicode.GetBytes("$to+"))
  if ($n -eq 0) { throw "no '$from+' version string in $path" }
  [IO.File]::WriteAllBytes($path, $bytes)
}

function Get-ProductVersion([string]$path) { (Get-Item $path).VersionInfo.ProductVersion }

# A windows-subsystem exe that exits at once but carries the new version, to exercise rollback.
function New-FailingExe([string]$dir, [string]$productVersion) {
  New-Item -ItemType Directory -Force $dir | Out-Null
  Set-Content "$dir\fail.c" 'int __stdcall WinMain(void* a, void* b, char* c, int d) { return 3; }'
  Set-Content "$dir\fail.rc" @"
1 VERSIONINFO
FILEVERSION 1,0,0,0
PRODUCTVERSION 1,0,0,0
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "ProductVersion", "$productVersion\0"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@
  $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
  $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
  $cmd = "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cd /d `"$dir`" && rc /nologo fail.rc && " +
         "cl /nologo fail.c fail.res /Fe:traytray.exe /link /SUBSYSTEM:WINDOWS >nul"
  & $env:ComSpec /c $cmd | Out-Null
  if (-not (Test-Path "$dir\traytray.exe")) { throw 'could not build the failing test exe' }
  "$dir\traytray.exe"
}

function Copy-Install([string]$dir, [string]$exe) {
  New-Item -ItemType Directory -Force $dir | Out-Null
  Copy-Item $exe (Join-Path $dir 'traytray.exe')
  Copy-Item (Join-Path $bin 'traytray_shell.dll') $dir
  Copy-Item (Join-Path $bin 'settings') $dir -Recurse
}

function Publish-Feed([string]$feed, [string]$pkg, [int]$port, [switch]$BadChecksum) {
  if (Test-Path $feed) { Remove-Item $feed -Recurse -Force }
  New-Item -ItemType Directory $feed | Out-Null
  $zipName = "TrayTray-$newVersion-win-x64.zip"
  $zip = Join-Path $feed $zipName
  $archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
  try {
    Get-ChildItem $pkg -Recurse -File | ForEach-Object {
      $entry = $_.FullName.Substring($pkg.Length + 1).Replace('\', '/')
      [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $_.FullName, $entry)
    }
  }
  finally { $archive.Dispose() }
  $hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
  if ($BadChecksum) { $hash = ('0' * 64) }
  [IO.File]::WriteAllText((Join-Path $feed 'SHA256SUMS.txt'), "$hash  $zipName`n")
  $base = "http://127.0.0.1:$port"
  @{
    tag_name = "v$newVersion"; html_url = "https://github.com/sinmentis/traytray/releases/tag/v$newVersion"
    draft = $false; prerelease = $false
    assets = @(
      @{ name = $zipName; browser_download_url = "$base/$zipName" },
      @{ name = 'SHA256SUMS.txt'; browser_download_url = "$base/SHA256SUMS.txt" })
  } | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $feed 'latest.json') -Encoding ascii
}

function Invoke-Ipc([string]$method) {
  $pipe = New-Object IO.Pipes.NamedPipeClientStream('.', $pipeName, [IO.Pipes.PipeDirection]::InOut)
  try { $pipe.Connect(1000) } catch { $pipe.Dispose(); return $null }
  try {
    $utf8 = New-Object Text.UTF8Encoding($false)
    $reader = New-Object IO.StreamReader($pipe, $utf8)
    $writer = New-Object IO.StreamWriter($pipe, $utf8)
    $writer.AutoFlush = $true
    $writer.Write("{`"id`":1,`"method`":`"$method`"}`n")
    $line = $reader.ReadLine()
    if (-not $line) { return $null }
    $o = $line | ConvertFrom-Json
    if ($o.error) { throw "$method failed: $($o.error.message)" }
    return $o.result
  }
  catch [IO.IOException] { return $null }
  finally { $pipe.Dispose() }
}

function Wait-Until([scriptblock]$condition, [int]$seconds, [string]$what) {
  $end = (Get-Date).AddSeconds($seconds)
  while ((Get-Date) -lt $end) {
    $r = & $condition
    if ($r) { return $r }
    Start-Sleep -Milliseconds 250
  }
  throw "timed out after $seconds s waiting for $what"
}

function Wait-UpdateState([string[]]$states, [int]$seconds = 60) {
  Wait-Until { $s = Invoke-Ipc 'getUpdateStatus'; if ($s -and $states -contains $s.state) { $s } } $seconds "update state $($states -join '/')"
}

function Get-ControllerUnder([string]$dir) {
  Get-Process traytray -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith("$dir\", 'OrdinalIgnoreCase') }
}

function Stop-Controller([string]$exe) {
  if (Test-Path $exe) { & $exe --quit | Out-Null }
  Start-Sleep -Milliseconds 500
}

function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok    $what" -ForegroundColor Green }
  else { Write-Host "  FAIL  $what" -ForegroundColor Red; $script:failures++ }
}

function Start-Install([string]$install, [int]$port, [bool]$helper) {
  $env:TRAYTRAY_UPDATE_FEED = "http://127.0.0.1:$port"
  if ($helper) { $env:TRAYTRAY_UPDATE_TEST_HELPER = '1' }
  Start-Process (Join-Path $install 'traytray.exe') | Out-Null
  Remove-Item Env:TRAYTRAY_UPDATE_FEED, Env:TRAYTRAY_UPDATE_TEST_HELPER -ErrorAction SilentlyContinue
  Wait-Until { Invoke-Ipc 'getState' } 20 'the controller pipe' | Out-Null
}

function Invoke-Scenario([string]$name, [int]$port) {
  Write-Host "scenario: $name" -ForegroundColor Cyan
  $dir = Join-Path $work $name
  $install = Join-Path $dir 'install'
  $pkg = Join-Path $dir 'package'
  $feed = Join-Path $dir 'feed'
  if (Test-Path $updateDir) { Remove-Item $updateDir -Recurse -Force }
  Copy-Install $install (Join-Path $bin 'traytray.exe')
  $newExe = Join-Path $dir 'new-traytray.exe'
  $helper = $name -like 'helper*'
  $kind = if ($name -eq 'helper') { 'success' } elseif ($name -eq 'helper-rollback') { 'rollback' } else { $name }
  if ($kind -eq 'rollback') {
    $newExe = New-FailingExe (Join-Path $dir 'failing') "$newVersion+e2e"
  } else {
    Copy-Item (Join-Path $bin 'traytray.exe') $newExe
    Set-ProductVersion $newExe $version $newVersion
  }
  Copy-Install $pkg $newExe
  Publish-Feed $feed $pkg $port -BadChecksum:($name -eq 'checksum')
  $server = Start-Process python -ArgumentList '-m', 'http.server', $port, '--bind', '127.0.0.1', '--directory', $feed `
    -WindowStyle Hidden -PassThru
  $exe = Join-Path $install 'traytray.exe'
  try {
    Start-Install $install $port $helper
    $bystander = $null
    if ($kind -eq 'success') {
      New-Item -ItemType Directory (Join-Path $install 'tools') | Out-Null
      Copy-Item "$env:SystemRoot\System32\PING.EXE" (Join-Path $install 'tools\ping.exe')
      $bystander = Start-Process (Join-Path $install 'tools\ping.exe') -ArgumentList '-n', '300', '127.0.0.1' -WindowStyle Hidden -PassThru
    }
    $before = Get-ProductVersion $exe
    [void](Invoke-Ipc 'checkUpdate')
    $s = Wait-UpdateState 'available', 'upToDate', 'error' 30
    Check ($s.state -eq 'available' -and $s.latest -eq $newVersion) "check offers $newVersion (state=$($s.state) $($s.detail))"
    if ($s.state -ne 'available') { return }
    $old = Get-ControllerUnder $install
    [void](Invoke-Ipc 'installUpdate')

    switch ($kind) {
      'success' {
        Wait-Until { $old.HasExited } 60 'the old controller to exit' | Out-Null
        Wait-Until { (Get-ProductVersion $exe) -like "$newVersion+*" } 60 'the new traytray.exe' | Out-Null
        # The helper cannot delete its own old image; the new controller removes it 60 s after start.
        Wait-Until { -not (Get-ChildItem $install -Filter '*.tt-old') -and -not (Test-Path (Join-Path $updateDir $newVersion)) } 120 'commit' | Out-Null
        Check ((Get-ProductVersion $exe) -like "$newVersion+*") 'traytray.exe replaced'
        Check ($null -ne (Get-ControllerUnder $install)) 'new controller running from the install directory'
        Check ($null -ne (Invoke-Ipc 'getState')) 'new controller answers IPC'
        Check (-not (Get-ChildItem $install -Filter '*.tt-old')) 'no *.tt-old left'
        Check (-not (Test-Path (Join-Path $updateDir 'result.json'))) 'result consumed by the new controller'
        Check (-not (Get-ChildItem $install -Filter '.tt-staging-*' -Force)) 'no helper staging left'
        Check (-not $bystander.HasExited) 'unrelated program in the install folder still running'
      }
      'checksum' {
        $s = Wait-UpdateState 'available' 60
        Check ($s.error -eq 'checksum') "install fails with checksum (error=$($s.error))"
        Check ((Get-ProductVersion $exe) -eq $before) 'installation unchanged'
        Check ($null -ne (Get-ControllerUnder $install)) 'controller still running'
      }
      'rollback' {
        Wait-Until { $old.HasExited } 60 'the old controller to exit' | Out-Null
        Wait-Until { (Get-ControllerUnder $install) -and (Get-ProductVersion $exe) -eq $before -and (Invoke-Ipc 'getState') } 90 'rollback' | Out-Null
        Check ((Get-ProductVersion $exe) -eq $before) 'old traytray.exe restored'
        Check (-not (Get-ChildItem $install -Filter '*.tt-old')) 'no *.tt-old left'
        $log = Get-Content (Join-Path $data 'logs\update.log') -Tail 30
        Check ([bool]($log | Select-String 'rolled back')) 'updater logged the rollback'
      }
    }
  }
  catch {
    Write-Host "  FAIL  $_" -ForegroundColor Red
    $script:failures++
  }
  finally {
    if ($bystander) { Stop-Process -Id $bystander.Id -Force -ErrorAction SilentlyContinue }
    Stop-Controller $exe
    Get-ControllerUnder $install | Stop-Process -Force -ErrorAction SilentlyContinue
    Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  }
}

$running = Get-Process traytray -ErrorAction SilentlyContinue | Where-Object Path | Select-Object -First 1
$runningPath = if ($running) { $running.Path }
$createdSentinel = -not (Test-Path $sentinel)
try {
  if ($runningPath) {
    Write-Host "stopping $runningPath for the test"
    Stop-Controller $runningPath
  }
  if ($createdSentinel) { Set-Content $sentinel 'update-e2e: keep shell hooks out during the test' }
  $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
  $listener.Start(); $port = $listener.LocalEndpoint.Port; $listener.Stop()
  Write-Host "updating $version -> $newVersion (feed port $port)"
  foreach ($s in $Scenario) { Invoke-Scenario $s $port }
}
finally {
  if ($createdSentinel) { Remove-Item $sentinel -ErrorAction SilentlyContinue }
  if (-not $KeepTemp) { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
  if ($runningPath) {
    Write-Host "restarting $runningPath"
    Start-Process $runningPath
  }
}
if ($failures) { Write-Host "$failures check(s) failed" -ForegroundColor Red; exit 1 }
Write-Host 'all update scenarios passed' -ForegroundColor Green
