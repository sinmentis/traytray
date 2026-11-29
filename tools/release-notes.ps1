#Requires -Version 5.1
<#
.SYNOPSIS
  Prints the CHANGELOG.md section for a version (without its heading), for use as release notes.
.PARAMETER BaseUrl
  Prefix for relative Markdown links, e.g. https://github.com/owner/repo/blob/v1.0.0
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)][string]$Version,
  [string]$BaseUrl
)
$ErrorActionPreference = 'Stop'
$changelog = Join-Path $PSScriptRoot '..\CHANGELOG.md'
if (-not (Test-Path $changelog)) { return }

$lines = Get-Content $changelog -Encoding UTF8
$heading = '^## \[' + [regex]::Escape($Version) + '\]'
$start = -1
for ($i = 0; $i -lt $lines.Count; $i++) {
  if ($lines[$i] -match $heading) { $start = $i + 1; break }
}
if ($start -lt 0 -or $start -ge $lines.Count) { return }

$section = foreach ($line in $lines[$start..($lines.Count - 1)]) {
  if ($line -match '^## \[' -or $line -match '^\[[^\]]+\]: ') { break }
  $line
}
$notes = ($section -join "`n").Trim()
if ($BaseUrl) {
  $prefix = $BaseUrl.TrimEnd('/') + '/'
  $notes = [regex]::Replace($notes, '\]\((?![a-zA-Z][a-zA-Z0-9+.-]*:|#|/)([^)\s]+)\)', { param($m) '](' + $prefix + $m.Groups[1].Value + ')' })
}
$notes
