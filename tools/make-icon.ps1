# Generates assets\traytray.ico (16-256 px, PNG frames) from assets\traytray.png.
param(
    [string]$Source = (Join-Path $PSScriptRoot '..\assets\traytray.png'),
    [string]$Out = (Join-Path $PSScriptRoot '..\assets\traytray.ico')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$src = [Drawing.Bitmap]::FromFile([IO.Path]::GetFullPath($Source))
try {
    function New-Frame([int]$size) {
        $bmp = New-Object Drawing.Bitmap $size, $size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [Drawing.Graphics]::FromImage($bmp)
        $g.SmoothingMode = 'AntiAlias'
        $g.InterpolationMode = 'HighQualityBicubic'
        $g.PixelOffsetMode = 'HighQuality'
        $g.CompositingQuality = 'HighQuality'
        $g.Clear([Drawing.Color]::Transparent)
        $g.DrawImage($src, 0, 0, $size, $size)
        $g.Dispose()
        $ms = New-Object IO.MemoryStream
        $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
        $bmp.Dispose()
        , $ms.ToArray()
    }

    $sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
    $frames = $sizes | ForEach-Object { , (New-Frame $_) }
    $fs = [IO.File]::Create([IO.Path]::GetFullPath($Out))
    try {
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
    }
    finally { $fs.Dispose() }
}
finally { $src.Dispose() }

