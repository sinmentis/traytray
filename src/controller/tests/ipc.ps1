# Tiny IPC client for traytray.exe (docs/architecture.md). Dev/test only.
#   powershell -File src\controller\tests\ipc.ps1 '{"id":1,"method":"getState"}' ['{"id":2,...}' ...]
#   powershell -File src\controller\tests\ipc.ps1 -Listen 30 '{"id":1,"method":"subscribe"}'
# Prints one response (or notification) per line; -Listen keeps reading notifications for N seconds.
[CmdletBinding(PositionalBinding = $false)]
param([int]$Listen = 0, [int]$TimeoutMs = 5000, [Parameter(ValueFromRemainingArguments = $true)][string[]]$Requests)
$session = (Get-Process -Id $PID).SessionId
$name = if ($env:TRAYTRAY_PIPE) { $env:TRAYTRAY_PIPE } else { "TrayTray.Control.$session" }
$pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', $name, [System.IO.Pipes.PipeDirection]::InOut)
$pipe.Connect($TimeoutMs)
$utf8 = New-Object System.Text.UTF8Encoding($false)
$reader = New-Object System.IO.StreamReader($pipe, $utf8)
$writer = New-Object System.IO.StreamWriter($pipe, $utf8)
$writer.AutoFlush = $true
foreach ($r in $Requests) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $writer.Write($r + "`n")
  do {
    $line = $reader.ReadLine()
    "[{0} ms] {1}" -f $sw.ElapsedMilliseconds, $line
  } while ($line -and $line.StartsWith('{"method"'))
}
if ($Listen -gt 0) {
  $end = (Get-Date).AddSeconds($Listen)
  while ((Get-Date) -lt $end) {
    $task = $reader.ReadLineAsync()
    if ($task.Wait([int][Math]::Max(1, ($end - (Get-Date)).TotalMilliseconds))) {
      "[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss.fff'), $task.Result
    }
  }
}
$pipe.Dispose()
