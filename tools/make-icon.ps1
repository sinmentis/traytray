# Generates assets\traytray.ico (16-256 px, PNG frames): two monitors with taskbars on a rounded square.
# The same shape is drawn at runtime by MakeIcon() in src\controller\controller.cpp.
param([string]$Out = (Join-Path $PSScriptRoot '..\assets\traytray.ico'))
Add-Type -AssemblyName System.Drawing

function New-Frame([int]$size) {
    $bmp = New-Object Drawing.Bitmap $size, $size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $s = [single]$size
    $r = $s / 5
    $bg = New-Object Drawing.Drawing2D.GraphicsPath
    $bg.AddArc(0, 0, 2 * $r, 2 * $r, 180, 90)
    $bg.AddArc($s - 2 * $r, 0, 2 * $r, 2 * $r, 270, 90)
    $bg.AddArc($s - 2 * $r, $s - 2 * $r, 2 * $r, 2 * $r, 0, 90)
    $bg.AddArc(0, $s - 2 * $r, 2 * $r, 2 * $r, 90, 90)
    $bg.CloseFigure()
    $g.FillPath((New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 0, 103, 192))), $bg)

    $m = $s / 6; $gap = $s / 12; $half = ($s - 2 * $m - $gap) / 2
    $top = $s * 0.3; $bottom = $s * 0.7
    $pen = [Math]::Max(1.0, $s / 24)
    $strip = [Math]::Max(1.5, $s / 10)
    $white = New-Object Drawing.SolidBrush ([Drawing.Color]::White)
    $outline = New-Object Drawing.Pen ([Drawing.Color]::White), $pen
    foreach ($x in @($m, ($m + $half + $gap))) {
        $g.DrawRectangle($outline, $x + $pen / 2, $top + $pen / 2, $half - $pen, $bottom - $top - $pen)
        $g.FillRectangle($white, $x, $bottom - $strip, $half, $strip)
    }
    $g.Dispose()
    $ms = New-Object IO.MemoryStream
    $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = $sizes | ForEach-Object { , (New-Frame $_) }
$fs = [IO.File]::Create([IO.Path]::GetFullPath($Out))
$w = New-Object IO.BinaryWriter $fs
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $d = if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }
    $w.Write([byte]$d); $w.Write([byte]$d); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$frames[$i].Length); $w.Write([uint32]$offset)
    $offset += $frames[$i].Length
}
foreach ($f in $frames) { $w.Write($f) }
$w.Dispose()
