# Dev/test helpers for runtime e2e on the reference machine (UIA, window lookup, screenshots, mouse, IPC).
#   Import-Module tools\e2e\e2e.psm1   (pwsh 7, Windows)
# Mouse helpers move the real cursor and click only at the given screen point; no keyboard input is ever sent.
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing
Add-Type -Namespace TT -Name N -MemberDefinition @'
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
public struct RECT { public int L, T, R, B; }
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
public struct POINT { public int X, Y; }
public delegate bool EnumProc(System.IntPtr h, System.IntPtr l);
[DllImport("user32.dll")] public static extern System.IntPtr SetThreadDpiAwarenessContext(System.IntPtr c);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, System.IntPtr e);
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, System.IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumChildWindows(System.IntPtr parent, EnumProc p, System.IntPtr l);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(System.IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(System.IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);
[DllImport("user32.dll")] public static extern bool PostMessage(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindow(string c, string n);
[DllImport("user32.dll")] public static extern bool PrintWindow(System.IntPtr h, System.IntPtr dc, uint f);
'@
[void][TT.N]::SetThreadDpiAwarenessContext([IntPtr]-4)  # per-monitor v2: physical coordinates everywhere

$script:Ev = "$env:LOCALAPPDATA\TrayTray\dev\ev\p1"
New-Item -ItemType Directory -Force $script:Ev | Out-Null
$script:Root = Resolve-Path "$PSScriptRoot\..\.."
$UIA = [System.Windows.Automation.AutomationElement]
$TS = [System.Windows.Automation.TreeScope]

function Get-TopWindows([string]$Class, [int]$ProcessId = 0, [switch]$All) {
  $list = New-Object System.Collections.ArrayList
  $cb = [TT.N+EnumProc] {
    param($h, $l)
    $sb = New-Object System.Text.StringBuilder 256
    [void][TT.N]::GetClassName($h, $sb, 256); $cls = $sb.ToString()
    $p = [uint32]0; [void][TT.N]::GetWindowThreadProcessId($h, [ref]$p)
    $vis = [TT.N]::IsWindowVisible($h)
    if ((-not $Class -or $cls -eq $Class) -and (-not $ProcessId -or $p -eq $ProcessId) -and ($All -or $vis)) {
      $r = New-Object TT.N+RECT; [void][TT.N]::GetWindowRect($h, [ref]$r)
      $t = New-Object System.Text.StringBuilder 256; [void][TT.N]::GetWindowText($h, $t, 256)
      [void]$list.Add([pscustomobject]@{ Hwnd = $h; Class = $cls; Title = $t.ToString(); Pid = $p; Visible = $vis; Rect = @($r.L, $r.T, $r.R, $r.B) })
    }
    $true
  }
  [void][TT.N]::EnumWindows($cb, [IntPtr]::Zero)
  $list
}

function Save-Shot([string]$Name, [int[]]$Rect = @(0, -1080, 3840, 2160)) {
  $w = $Rect[2] - $Rect[0]; $h = $Rect[3] - $Rect[1]
  $bmp = New-Object System.Drawing.Bitmap $w, $h
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($Rect[0], $Rect[1], 0, 0, (New-Object System.Drawing.Size $w, $h))
  $path = Join-Path $script:Ev ("{0}-{1}.png" -f (Get-Date -Format 'HHmmss'), $Name)
  $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
  $g.Dispose(); $bmp.Dispose()
  $path
}

# Captures one window's content without changing z-order or focus (PW_RENDERFULLCONTENT).
function Save-WindowShot([IntPtr]$Hwnd, [string]$Name) {
  $r = New-Object TT.N+RECT; [void][TT.N]::GetWindowRect($Hwnd, [ref]$r)
  $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
  $g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
  [void][TT.N]::PrintWindow($Hwnd, $dc, 2); $g.ReleaseHdc($dc)
  $path = Join-Path $script:Ev ("{0}-{1}.png" -f (Get-Date -Format 'HHmmss'), $Name)
  $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $g.Dispose(); $bmp.Dispose()
  $path
}

function Get-Cursor { $p = New-Object TT.N+POINT; [void][TT.N]::GetCursorPos([ref]$p); @($p.X, $p.Y) }
function Move-Cursor([int]$X, [int]$Y) { [void][TT.N]::SetCursorPos($X, $Y) }
function Invoke-Click([int]$X, [int]$Y, [switch]$Right) {
  [void][TT.N]::SetCursorPos($X, $Y); Start-Sleep -Milliseconds 150
  if ($Right) { [TT.N]::mouse_event(0x0008, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 40; [TT.N]::mouse_event(0x0010, 0, 0, 0, [IntPtr]::Zero) }
  else { [TT.N]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 40; [TT.N]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero) }
}

# UIA
function Get-UiaWindow([int]$ProcessId) {
  $c = New-Object System.Windows.Automation.PropertyCondition($UIA::ProcessIdProperty, $ProcessId)
  $UIA::RootElement.FindFirst($TS::Children, $c)
}
function Get-UiaFromHwnd([IntPtr]$Hwnd) { $UIA::FromHandle($Hwnd) }
function Get-UiaAll($Root) { $Root.FindAll($TS::Descendants, [System.Windows.Automation.Condition]::TrueCondition) }
function Format-Uia($Elements) {
  foreach ($e in $Elements) {
    try {
      $c = $e.Current; $r = $c.BoundingRectangle
      $tog = $null; $p = $null
      if ($e.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$p)) { $tog = $p.Current.ToggleState }
      [pscustomobject]@{ Type = $c.ControlType.ProgrammaticName -replace 'ControlType\.', ''; Name = $c.Name; Id = $c.AutomationId; Class = $c.ClassName
        Toggle = $tog; Enabled = $c.IsEnabled; Rect = if ($r.IsEmpty) { '' } else { '{0},{1},{2},{3}' -f [int]$r.Left, [int]$r.Top, [int]$r.Right, [int]$r.Bottom } }
    } catch {}
  }
}
function Find-Uia($Root, [string]$Name, [string]$Type, [string]$Id, [switch]$Like) {
  foreach ($e in (Get-UiaAll $Root)) {
    try {
      $c = $e.Current
      if ($Name -and -not ($(if ($Like) { $c.Name -like $Name } else { $c.Name -eq $Name }))) { continue }
      if ($Type -and ($c.ControlType.ProgrammaticName -replace 'ControlType\.', '') -ne $Type) { continue }
      if ($Id -and $c.AutomationId -ne $Id) { continue }
      $e
    } catch {}
  }
}
function Invoke-Uia($El) {
  $p = $null
  if ($El.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$p)) { $p.Toggle(); return 'toggle' }
  if ($El.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$p)) { $p.Invoke(); return 'invoke' }
  if ($El.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$p)) { $p.Select(); return 'select' }
  if ($El.TryGetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern, [ref]$p)) { $p.Expand(); return 'expand' }
  throw "no actionable pattern on '$($El.Current.Name)'"
}
function Get-Toggle($El) { $p = $null; if ($El.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$p)) { "$($p.Current.ToggleState)" } }
function Get-Center($El) { $r = $El.Current.BoundingRectangle; @([int](($r.Left + $r.Right) / 2), [int](($r.Top + $r.Bottom) / 2)) }

# Taskbars: primary Shell_TrayWnd + Shell_SecondaryTrayWnd.
function Get-Taskbars { @(Get-TopWindows -Class 'Shell_TrayWnd') + @(Get-TopWindows -Class 'Shell_SecondaryTrayWnd') }
function Get-SecondaryTaskbar { Get-TopWindows -Class 'Shell_SecondaryTrayWnd' | Select -First 1 }
function Get-TrayItems($Taskbar) { Format-Uia (Get-UiaAll (Get-UiaFromHwnd $Taskbar.Hwnd)) | ? { $_.Rect } }

# IPC to the running controller (docs/architecture.md). Returns the parsed result (throws on error).
function Invoke-Ipc([string]$Method, $Params = @{}) {
  $json = @{ id = 1; method = $Method; params = $Params } | ConvertTo-Json -Compress -Depth 6
  $line = (& "$script:Root\src\controller\tests\ipc.ps1" $json | Select -Last 1) -replace '^\[\d+ ms\] ', ''
  $o = $line | ConvertFrom-Json
  if ($o.error) { throw "$Method -> $($o.error.code): $($o.error.message)" }
  $o.result
}

Export-ModuleMember -Function * -Variable Ev
