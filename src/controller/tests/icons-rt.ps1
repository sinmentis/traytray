# Runtime test of the controller's icon model with our OWN test icons only (no injection).
# Requires a running controller started with TRAYTRAY_SHOWALL_ONLY=testicon.exe (so show-all never
# touches real entries) and the S1 test icon (spikes/s1-icons testicon.exe).
#   $env:TRAYTRAY_PIPE='TrayTray.Control.dev'; $env:TRAYTRAY_SHOWALL_ONLY='testicon.exe'; build\bin\traytray.exe
#   pwsh -File src\controller\tests\icons-rt.ps1 -TestIcon <path\testicon.exe>
# Snapshots NotifyIconSettings first; deletes the test keys and restores UIOrderList afterwards.
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$TestIcon, [string]$Out = "$env:LOCALAPPDATA\TrayTray\snapshots")
$ErrorActionPreference = 'Stop'
$root = 'HKCU:\Control Panel\NotifyIconSettings'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
New-Item -ItemType Directory -Force $Out | Out-Null
& reg.exe export 'HKCU\Control Panel\NotifyIconSettings' "$Out\icons-rt-$stamp.reg" /y | Out-Null
$uio = (Get-ItemProperty $root).UIOrderList
$results = [ordered]@{}
function Note($k, $v) { $results[$k] = $v; "{0,-42} {1}" -f $k, $v }

$session = (Get-Process -Id $PID).SessionId
$name = if ($env:TRAYTRAY_PIPE) { $env:TRAYTRAY_PIPE } else { "TrayTray.Control.$session" }
$pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', $name, [System.IO.Pipes.PipeDirection]::InOut)
$pipe.Connect(3000)
$utf8 = New-Object System.Text.UTF8Encoding($false)
$reader = New-Object System.IO.StreamReader($pipe, $utf8)
$writer = New-Object System.IO.StreamWriter($pipe, $utf8); $writer.AutoFlush = $true
$script:pending = $null
$script:notes = New-Object System.Collections.ArrayList
$clock = [Diagnostics.Stopwatch]::StartNew()
function ReadLine([int]$ms) {
  if (-not $script:pending) { $script:pending = $reader.ReadLineAsync() }
  if (-not $script:pending.Wait($ms)) { return $null }
  $l = $script:pending.Result; $script:pending = $null; return $l
}
$script:nextId = 1
function Req($method, $params = @{}) {
  $id = $script:nextId++
  $writer.Write((@{ id = $id; method = $method; params = $params } | ConvertTo-Json -Compress -Depth 5) + "`n")
  while ($true) {
    $l = ReadLine 10000; if (-not $l) { throw "no response to $method" }
    $o = $l | ConvertFrom-Json
    if ($o.id -eq $id) { if ($o.error) { throw "$method -> $($o.error.code): $($o.error.message)" }; return $o.result }
    [void]$script:notes.Add([pscustomobject]@{ t = $clock.ElapsedMilliseconds; o = $o })
  }
}
# Waits for an iconsChanged notification satisfying $pred; returns ms since $since (clock ms) or -1.
function WaitIcons([scriptblock]$pred, [long]$since, [int]$timeoutMs = 3000) {
  $end = $clock.ElapsedMilliseconds + $timeoutMs
  while ($clock.ElapsedMilliseconds -lt $end) {
    foreach ($n in @($script:notes)) {
      if ($n.t -ge $since -and $n.o.method -eq 'iconsChanged' -and (& $pred $n.o.params)) { $script:notes.Remove($n) | Out-Null; return $n.t - $since }
    }
    $l = ReadLine 50
    if ($l) { [void]$script:notes.Add([pscustomobject]@{ t = $clock.ElapsedMilliseconds; o = ($l | ConvertFrom-Json) }) }
  }
  return -1
}
# GUID icons (new GUID per run): Explorer does not recreate a deleted key for a reused exe+UID.
# The new test key is the testicon.exe key that did not exist before (InitialTooltip may be empty).
$known = @{}; Get-ChildItem $root | % { $known[$_.PSChildName] = 1 }
function NewKey {
  $k = Get-ChildItem $root | ? { -not $known.ContainsKey($_.PSChildName) -and (Get-ItemProperty $_.PSPath).ExecutablePath -like '*testicon.exe' } | Select -First 1
  if ($k) { $known[$k.PSChildName] = 1 }
  return $k
}
function Promoted($key) { (Get-ItemProperty $key.PSPath).IsPromoted }

$procs = @()
try {
  Req 'subscribe' | Out-Null
  Req 'setShowAll' @{ enabled = $false } | Out-Null
  # 1) New icon appears (show-all off) -> undecided, reported via iconsChanged.
  $t0 = $clock.ElapsedMilliseconds
  $procs += Start-Process $TestIcon -ArgumentList '--guid', 'new', '--tip', "TrayTray P1 A $run", '--secs', '300' -PassThru -WindowStyle Hidden
  $deadline = (Get-Date).AddSeconds(5); while (-not ($a = NewKey) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 5 }
  if (-not $a) { throw 'test icon A key not created' }
  $idA = $a.PSChildName
  $lat = WaitIcons { param($p) @($p.items | ? { $_.id -eq $idA -and $_.state -eq 'undecided' }).Count -gt 0 } $t0 4000
  Note 'A new icon -> iconsChanged undecided (ms from start)' $lat
  Note 'A IsPromoted (show-all off)' ("{0}" -f (Promoted $a))

  # 2) Enable show-all -> A promoted + ledger.
  $r = Req 'setShowAll' @{ enabled = $true }
  Note 'setShowAll(true) result showAll' $r.showAll
  Note 'A IsPromoted after show-all' (Promoted $a)
  Note 'A in ledger' ((Get-Content "$env:LOCALAPPDATA\TrayTray\iconledger.json" -Raw) -match $idA)

  # 3) Future icon B -> promoted automatically; latency from NIM_ADD (key creation) to IsPromoted=1.
  $procs += Start-Process $TestIcon -ArgumentList '--guid', 'new', '--tip', "TrayTray P1 B $run", '--secs', '300' -PassThru -WindowStyle Hidden
  $sw = [Diagnostics.Stopwatch]::StartNew(); $tKey = $null; $tProm = $null; $b = $null
  while ($sw.ElapsedMilliseconds -lt 5000 -and -not $tProm) {
    if (-not $b) { $b = NewKey }
    if ($b -and -not $tKey) { $tKey = $sw.ElapsedMilliseconds }
    if ($b -and (Promoted $b) -eq 1) { $tProm = $sw.ElapsedMilliseconds }
    Start-Sleep -Milliseconds 2
  }
  if (-not $b) { throw 'test icon B key not created' }
  $idB = $b.PSChildName
  Note 'B key seen (ms after launch)' $tKey
  Note 'B promoted by show-all (ms after key)' ($tProm - $tKey)

  # 4) User hides B in Windows (IsPromoted=0, what Settings writes) -> sync to TrayTray, never re-promoted.
  Start-Sleep -Milliseconds 500; ReadLine 10 | Out-Null
  $t0 = $clock.ElapsedMilliseconds
  Set-ItemProperty $b.PSPath IsPromoted 0 -Type DWord
  $lat = WaitIcons { param($p) @($p.items | ? { $_.id -eq $idB -and $_.state -eq 'hidden' }).Count -gt 0 } $t0 2000
  Note 'Windows->TrayTray sync B hidden (ms)' $lat
  Start-Sleep -Seconds 2
  Note 'B still 0 after 2 s (not overridden)' (Promoted $b)

  # 5) User shows A then hides via Windows again? Keep A as show-all promoted. Restore preferences.
  $r = Req 'restoreIconPreferences'
  Note 'restore: restored / skipped' ("{0} / {1}" -f $r.restored, $r.skipped)
  Note 'A IsPromoted after restore (absent=$null)' ("[{0}]" -f (Promoted $a))
  Note 'B IsPromoted after restore (user 0 kept)' (Promoted $b)
  Note 'showAll after restore' $r.showAll

  # 6) TrayTray -> Windows toggle.
  $r = Req 'setIconPromoted' @{ id = $idA; promoted = $true }
  Note 'setIconPromoted(A,true) -> reg / result' ("{0} / {1}" -f (Promoted $a), ($r.items | ? id -eq $idA).state)
  $r = Req 'setIconPromoted' @{ id = $idA; promoted = $false }
  Note 'setIconPromoted(A,false) -> reg / result' ("{0} / {1}" -f (Promoted $a), ($r.items | ? id -eq $idA).state)

  # 7) getIcons shape.
  $sw = [Diagnostics.Stopwatch]::StartNew(); $g = Req 'getIcons'; $ms = $sw.ElapsedMilliseconds
  $ia = $g.items | ? id -eq $idA
  Note 'getIcons ms / total / promoted / hidden / unmanaged' ("{0} / {1} / {2} / {3} / {4}" -f $ms, $g.counts.total, $g.counts.promoted, $g.counts.hidden, $g.counts.unmanaged)
  Note 'A name / png bytes(b64) / manageable' ("{0} / {1} / {2}" -f $ia.name, $ia.iconPng.Length, $ia.manageable)
  Note 'system icons (unmanageable)' ((@($g.items | ? { -not $_.manageable }) | % name) -join ' | ')
  $regAll = @(Get-ChildItem $root).Count
  Note 'registry entries vs listed manageable' ("{0} vs {1}" -f $regAll, @($g.items | ? manageable).Count)
} finally {
  $procs | % { if (-not $_.HasExited) { $_.Kill() } }
  Start-Sleep -Milliseconds 500
  try { Req 'setShowAll' @{ enabled = $false } | Out-Null } catch {}
  Get-ChildItem $root | ? { (Get-ItemProperty $_.PSPath).ExecutablePath -like '*testicon.exe' } | % { Remove-Item $_.PSPath -Recurse }
  if ($uio) { Set-ItemProperty $root UIOrderList $uio -Type Binary }
  "cleanup: test keys deleted, UIOrderList restored; snapshot $Out\icons-rt-$stamp.reg"
}
