# End-to-end check with the real traytray_shell.dll through the controller. NEEDS A RUNTIME SLOT.
#   pwsh -File src\controller\tests\rt-e2e.ps1 -ShellDll <path\traytray_shell.dll>
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$ShellDll)
$ErrorActionPreference = 'Stop'
$exe = Resolve-Path "$PSScriptRoot\..\..\..\build\bin\traytray.exe"
$env:TRAYTRAY_PIPE = 'TrayTray.Control.rt'
Add-Type -Namespace U -Name E -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr FindWindow(string c, string n);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);
'@
$clock = [Diagnostics.Stopwatch]::StartNew()
function Log($m) { "{0,8:N1}s  {1}" -f ($clock.ElapsedMilliseconds / 1000), $m }
function ShellPid { $p = 0; $h = [U.E]::FindWindow('Shell_TrayWnd', $null); if ($h -eq [IntPtr]::Zero) { return 0 }; [void][U.E]::GetWindowThreadProcessId($h, [ref]$p); $p }
function Ipc($json) { (& "$PSScriptRoot\ipc.ps1" $json) -replace '^\[\d+ ms\] ', '' | ConvertFrom-Json }
function State { (Ipc '{"id":1,"method":"getState"}').result }
function Summ($s) {
  $m = ($s.monitors | ? connected | % { "{0}{1}:cfg={2},req={3},eff={4}" -f $_.index, ($(if ($_.primary) { 'P' } else { '' })), [int]$_.configuredTray, [int]$_.requestedTray, [int]$_.effectiveTray }) -join ' '
  $sh = ($s.shell | % { "{0}/{1}:{2}[{3}]{4}" -f $_.host, $_.pid, $_.state, ($_.features -join ','), $(if ($_.reason) { " '" + $_.reason + "'" }) }) -join ' | '
  "mode={0} primaryHidden={1} traysShown={2} | {3} | {4} | notes: {5}" -f $s.mode, $s.effective.primaryHidden, $s.effective.traysShown, $m, $sh, ($s.effective.notes -join '; ')
}
function WaitState([scriptblock]$cond, [int]$timeoutS) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while ($sw.Elapsed.TotalSeconds -lt $timeoutS) { $s = State; if (& $cond $s) { return [Math]::Round($sw.Elapsed.TotalSeconds, 2) }; Start-Sleep -Milliseconds 200 }
  return -1
}
$applied = { param($s) $s.effective.primaryHidden -and @($s.monitors | ? { $_.connected -and -not $_.primary -and $_.effectiveTray }).Count -ge 1 }

if (Get-Process traytray -ErrorAction SilentlyContinue) { throw "traytray.exe already running" }
Log "starting controller with $ShellDll"
$ctl = Start-Process $exe -ArgumentList '--shell-dll', "`"$ShellDll`"" -PassThru
Start-Sleep 2
$sec = ((State).monitors | ? { $_.connected -and -not $_.primary } | Select -First 1).id
try {
  [void](Ipc (@{ id = 2; method = 'setLayout'; params = @{ trayMonitors = @($sec); hidePrimaryTray = $true } } | ConvertTo-Json -Compress -Depth 4))
  Log ("setLayout(secondary, hidePrimary) -> applied (s) = {0}" -f (WaitState $applied 60))
  Log (Summ (State))
  [void](Ipc '{"id":3,"method":"setEnabled","params":{"enabled":false}}')
  Log ("pause -> native reported (s) = {0}" -f (WaitState { param($s) -not $s.effective.primaryHidden -and @($s.monitors | ? { $_.primary -and $_.effectiveTray }).Count -eq 1 -and @($s.monitors | ? { -not $_.primary -and $_.effectiveTray }).Count -eq 0 } 15))
  Log (Summ (State))
  [void](Ipc '{"id":4,"method":"setEnabled","params":{"enabled":true}}')
  Log ("resume -> applied (s) = {0}" -f (WaitState $applied 60))
  Log "waiting 95 s (outside the breaker window) before the Explorer crash"
  Start-Sleep 95
  $old = ShellPid; Log "killing explorer pid $old"; (Get-Process -Id $old).Kill()
  $sw = [Diagnostics.Stopwatch]::StartNew()
  while (-not ((ShellPid) -and (ShellPid) -ne $old)) { Start-Sleep -Milliseconds 100 }
  Log ("explorer crash -> native taskbar back (s) = {0:N2}" -f $sw.Elapsed.TotalSeconds)
  Log ("explorer crash -> TrayTray layout applied (s from crash) = {0}" -f ([Math]::Round($sw.Elapsed.TotalSeconds + (WaitState $applied 60), 2)))
  Log (Summ (State))
} finally {
  try { [void](Ipc '{"id":9,"method":"setLayout","params":{"trayMonitors":[],"hidePrimaryTray":false}}') } catch {}
  Start-Sleep 2
  Log (Summ (State))
  & $exe --quit | Out-Null
  Log ("exit -> {0}" -f ((& $exe --status | Select-String 'health') -join ''))
}
