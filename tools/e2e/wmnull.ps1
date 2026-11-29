# Samples taskbar responsiveness: SendMessageTimeout(WM_NULL) round trip to every taskbar window, once per interval.
#   pwsh -File tools\e2e\wmnull.ps1 -Minutes 30 [-IntervalMs 1000] [-Out file.csv]
# Prints p50/p99/max per taskbar class at the end (ms).
param([double]$Minutes = 30, [int]$IntervalMs = 1000, [string]$Out = "$env:LOCALAPPDATA\TrayTray\baseline\wmnull-$(Get-Date -Format yyyyMMdd-HHmmss).csv")
Add-Type -Namespace W -Name N -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowEx(System.IntPtr p, System.IntPtr a, string c, string n);
[DllImport("user32.dll")] public static extern System.IntPtr SendMessageTimeout(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l, uint f, uint t, out System.IntPtr r);
'@
$samples = @{}
"t_s,class,ms" | Set-Content $Out
$sw = [Diagnostics.Stopwatch]::StartNew(); $end = $Minutes * 60
while ($sw.Elapsed.TotalSeconds -lt $end) {
  foreach ($cls in 'Shell_TrayWnd', 'Shell_SecondaryTrayWnd') {
    $h = [IntPtr]::Zero
    while (($h = [W.N]::FindWindowEx([IntPtr]::Zero, $h, $cls, $null)) -ne [IntPtr]::Zero) {
      $r = [IntPtr]::Zero; $t = [Diagnostics.Stopwatch]::StartNew()
      [void][W.N]::SendMessageTimeout($h, 0, [IntPtr]::Zero, [IntPtr]::Zero, 2, 5000, [ref]$r)  # SMTO_ABORTIFHUNG
      $ms = $t.Elapsed.TotalMilliseconds
      if (-not $samples[$cls]) { $samples[$cls] = New-Object System.Collections.Generic.List[double] }
      $samples[$cls].Add($ms); "{0:N1},{1},{2:N3}" -f $sw.Elapsed.TotalSeconds, $cls, $ms | Add-Content $Out
    }
  }
  Start-Sleep -Milliseconds $IntervalMs
}
foreach ($k in $samples.Keys) {
  $v = $samples[$k] | Sort-Object; $n = $v.Count
  "{0}: n={1} p50={2:N3} p99={3:N3} max={4:N3} ms" -f $k, $n, $v[[int][Math]::Floor(($n - 1) * 0.5)], $v[[int][Math]::Floor(($n - 1) * 0.99)], $v[$n - 1]
}
"csv: $Out"
