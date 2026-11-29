# Injection runtime test for traytray.exe. NEEDS A RUNTIME SLOT (restarts Explorer several times).
# The script never injects: only the controller does. It uses the harmless Phase 0 test DLL.
#   pwsh -File src\controller\tests\rt-inject.ps1 [-SkipBreaker] [-SkipHotkey]
[CmdletBinding()]
param([switch]$SkipBreaker, [switch]$SkipHotkey, [switch]$SkipShellHost)
$ErrorActionPreference = 'Stop'
$bin = Resolve-Path "$PSScriptRoot\..\..\..\build\bin"
$exe = "$bin\traytray.exe"
$dll = "$bin\traytray-testdll.dll"
$injectDir = "$env:LOCALAPPDATA\TrayTray\inject\"
$sentinel = "$env:LOCALAPPDATA\TrayTray\disable"
$env:TRAYTRAY_PIPE = 'TrayTray.Control.rt'
Add-Type -Namespace U -Name N -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr FindWindow(string c, string n);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);
[DllImport("user32.dll")] public static extern System.IntPtr SendMessageTimeout(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l, uint f, uint t, out System.IntPtr r);
[DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, System.IntPtr extra);
[DllImport("kernel32.dll")] public static extern System.IntPtr OpenProcess(uint access, bool inherit, uint pid);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(System.IntPtr h);
'@
$clock = [Diagnostics.Stopwatch]::StartNew()
function Log($m) { "{0,8:N1}s  {1}" -f ($clock.ElapsedMilliseconds / 1000), $m }
function ShellPid { $p = 0; $h = [U.N]::FindWindow('Shell_TrayWnd', $null); if ($h -eq [IntPtr]::Zero) { return 0 }; [void][U.N]::GetWindowThreadProcessId($h, [ref]$p); $p }
function TaskbarOk { $h = [U.N]::FindWindow('Shell_TrayWnd', $null); if ($h -eq [IntPtr]::Zero) { return $false }; $r = [IntPtr]::Zero; [U.N]::SendMessageTimeout($h, 0, 0, 0, 2, 1000, [ref]$r) -ne [IntPtr]::Zero }
# Protected ShellHost instances deny access (the controller skips them too); only accessible hosts count.
# Same rights the injector requests (CREATE_THREAD|VM_OPERATION|VM_WRITE|VM_READ|QUERY_INFORMATION|SYNCHRONIZE); handle only.
function Accessible($procId) { $h = [U.N]::OpenProcess(0x0010043A, $false, $procId); if ($h -eq [IntPtr]::Zero) { return $false }; [void][U.N]::CloseHandle($h); $true }
function Targets { @(ShellPid) + @(Get-Process ShellHost -ErrorAction SilentlyContinue | ? SessionId -eq (Get-Process -Id $PID).SessionId | % Id) | ? { $_ -and (Accessible $_) } }
function Loaded($procId) { try { @((Get-Process -Id $procId).Modules | ? { $_.FileName -like "$injectDir*" }).Count -gt 0 } catch { $false } }
function LoadedCount { @(Targets | ? { Loaded $_ }).Count }
function WaitFor([scriptblock]$cond, [int]$timeoutS) { $sw = [Diagnostics.Stopwatch]::StartNew(); while ($sw.Elapsed.TotalSeconds -lt $timeoutS) { if (& $cond) { return [Math]::Round($sw.Elapsed.TotalSeconds, 2) }; Start-Sleep -Milliseconds 100 }; return -1 }
function Ipc($json) { (& "$PSScriptRoot\ipc.ps1" $json) -replace '^\[\d+ ms\] ', '' | ConvertFrom-Json }
function KillExplorer { $p = ShellPid; Log "killing explorer pid $p (simulated crash)"; (Get-Process -Id $p).Kill() }
$res = [ordered]@{}
function Note($k, $v) { $res[$k] = $v; Log "$k = $v" }

if (Test-Path $sentinel) { throw "sentinel present; clear it first" }
if ((Get-Process traytray -ErrorAction SilentlyContinue)) { throw "a traytray.exe is already running; quit it first" }
if (-not (TaskbarOk)) { throw "taskbar not healthy before the test" }

Log "starting controller with test DLL"
$ctl = Start-Process $exe -ArgumentList '--shell-dll', "`"$dll`"" -PassThru
Start-Sleep 2
$st = Ipc '{"id":1,"method":"getState"}'
$sec = ($st.result.monitors | ? { $_.connected -and -not $_.primary } | Select -First 1).id
if (-not $sec) { throw "no secondary monitor" }
try {
  # 1) Non-native layout -> controller injects explorer + every ShellHost.
  $n = @(Targets).Count
  [void](Ipc (@{ id = 2; method = 'setLayout'; params = @{ trayMonitors = @($sec); hidePrimaryTray = $false } } | ConvertTo-Json -Compress -Depth 4))
  Note 'inject all targets after setLayout (s)' (WaitFor { (LoadedCount) -eq @(Targets).Count } 30)
  Note 'targets / loaded' ("{0} / {1}" -f @(Targets).Count, (LoadedCount))
  $injectedAt = $clock.Elapsed.TotalSeconds

  # 2) Pause unloads via kill switch; resume re-injects.
  [void](Ipc '{"id":3,"method":"setEnabled","params":{"enabled":false}}')
  Note 'pause -> all modules unloaded (s)' (WaitFor { (LoadedCount) -eq 0 } 10)
  [void](Ipc '{"id":4,"method":"setEnabled","params":{"enabled":true}}')
  Note 'resume -> re-injected (s)' (WaitFor { (LoadedCount) -eq @(Targets).Count } 30)
  $injectedAt = $clock.Elapsed.TotalSeconds

  # 3) ShellHost recycle (> 90 s after injection, so it does not count toward the breaker).
  $wait = 95 - ($clock.Elapsed.TotalSeconds - $injectedAt)
  if ($wait -gt 0) { Log ("waiting {0:N0} s so kills are outside the 90 s breaker window" -f $wait); Start-Sleep -Seconds $wait }
  if (-not $SkipShellHost) {
    $sh = Get-Process ShellHost -ErrorAction SilentlyContinue | ? { Loaded $_.Id } | Select -First 1
    if ($sh) {
      Log "killing ShellHost pid $($sh.Id)"; $sh.Kill()
      $new = WaitFor { @(Get-Process ShellHost -ErrorAction SilentlyContinue | ? Id -ne $sh.Id).Count -gt 0 } 20
      Note 'new ShellHost appeared (s)' $new
      if ($new -ge 0) { Note 'new ShellHost injected (s after appear)' (WaitFor { (LoadedCount) -eq @(Targets).Count } 20) }
    }
  }

  # 4) Explorer crash outside the 90 s window -> native back, then TrayTray re-injects. No trip.
  $old = ShellPid; KillExplorer
  Note 'explorer crash -> native taskbar back (s)' (WaitFor { (ShellPid) -ne 0 -and (ShellPid) -ne $old -and (TaskbarOk) } 30)
  Note 'explorer crash -> re-injected (s from native)' (WaitFor { $p = ShellPid; $p -and (Loaded $p) } 30)
  Note 'breaker tripped after 1 late crash' ((Ipc '{"id":5,"method":"getState"}').result.safety.breakerTripped)

  # 5) Crash loop: two deaths within 90 s of injection -> trip, controller keeps running.
  if (-not $SkipBreaker) {
    KillExplorer
    [void](WaitFor { $p = ShellPid; $p -and (Loaded $p) } 30)
    Log "re-injected; crashing again within 90 s"
    KillExplorer
    Note 'trip -> sentinel written (s)' (WaitFor { Test-Path $sentinel } 15)
    Note 'trip -> native taskbar healthy (s)' (WaitFor { (TaskbarOk) -and (LoadedCount) -eq 0 } 30)
    Start-Sleep 12  # past the re-inject delay: nothing may be injected now
    $s = (Ipc '{"id":6,"method":"getState"}').result
    Note 'after trip: controller alive / breakerTripped / modules' ("{0} / {1} / {2}" -f (-not $ctl.HasExited), $s.safety.breakerTripped, (LoadedCount))
    & $exe --clear-sentinel | Out-Null
    Note '--clear-sentinel -> re-injected without restart (s)' (WaitFor { (LoadedCount) -eq @(Targets).Count -and (LoadedCount) -gt 0 } 30)
    Note 'after clear: breakerTripped' ((Ipc '{"id":7,"method":"getState"}').result.safety.breakerTripped)
  }

  # 6) Emergency hotkey Ctrl+Alt+Shift+F12 (synthesized input).
  if (-not $SkipHotkey) {
    foreach ($vk in 0x11, 0x12, 0x10) { [U.N]::keybd_event($vk, 0, 0, [IntPtr]::Zero) }
    [U.N]::keybd_event(0x7B, 0, 0, [IntPtr]::Zero); [U.N]::keybd_event(0x7B, 0, 2, [IntPtr]::Zero)
    foreach ($vk in 0x10, 0x12, 0x11) { [U.N]::keybd_event($vk, 0, 2, [IntPtr]::Zero) }
    Note 'hotkey -> modules unloaded (s)' (WaitFor { (LoadedCount) -eq 0 } 10)
    Note 'hotkey -> sentinel / taskbar ok' ("{0} / {1}" -f (Test-Path $sentinel), (TaskbarOk))
    [void](Ipc '{"id":8,"method":"setEnabled","params":{"enabled":true}}')
    Note 'resume after hotkey -> re-injected (s)' (WaitFor { (LoadedCount) -eq @(Targets).Count -and (LoadedCount) -gt 0 } 30)
  }
} finally {
  try { [void](Ipc '{"id":9,"method":"setLayout","params":{"trayMonitors":[],"hidePrimaryTray":false}}') } catch {}
  & $exe --quit | Out-Null
  Note 'exit -> modules unloaded / taskbar ok' ("{0} / {1}" -f (LoadedCount), (TaskbarOk))
  if (Test-Path $sentinel) { & $exe --clear-sentinel | Out-Null }
}
$res | ConvertTo-Json | Set-Content "$env:LOCALAPPDATA\TrayTray\logs\rt-inject-$(Get-Date -Format yyyyMMdd-HHmmss).json"
