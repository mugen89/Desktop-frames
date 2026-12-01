# Generates res\app.ico (multi-resolution: 16..256) for DeskFrames.
# Usage:  powershell -ExecutionPolicy Bypass -File tools\make_icon.ps1
param([string]$OutFile = (Join-Path $PSScriptRoot '..\res\app.ico'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function New-RoundedRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    if ($r -le 0.01) { $p.AddRectangle((New-Object System.Drawing.RectangleF($x, $y, $w, $h))); return ,$p }
    $d = [single]($r * 2)
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return ,$p
}

function New-Brush([int]$a, [int]$r, [int]$g, [int]$b) {
    return New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb($a, $r, $g, $b))
}

function Render-Icon([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)
    $f = $s / 256.0

    # Background tile: teal -> blue diagonal gradient
    $m = [Math]::Max(0.5, 8 * $f)
    $bg = New-RoundedRect $m $m ($s - 2 * $m) ($s - 2 * $m) ([Math]::Max(2.5, 54 * $f))
    $c1 = [System.Drawing.Color]::FromArgb(255, 32, 178, 160)
    $c2 = [System.Drawing.Color]::FromArgb(255, 22, 92, 190)
    $br = New-Object System.Drawing.Drawing2D.LinearGradientBrush((New-Object System.Drawing.PointF(0, 0)), (New-Object System.Drawing.PointF($s, $s)), $c1, $c2)
    $g.FillPath($br, $bg)

    if ($s -le 24) {
        # Simplified glyph for tiny sizes: a frame with a title bar and 2x2 tiles
        $px = [single]($s / 16.0)
        $g.FillRectangle((New-Brush 120 0 0 0), [single](3 * $px), [single](4 * $px), [single](10 * $px), [single](9 * $px))
        $g.FillRectangle((New-Brush 255 255 255 255), [single](3 * $px), [single](4 * $px), [single](10 * $px), [single](2 * $px))
        $t = New-Brush 240 255 255 255
        foreach ($cx in 4.5, 8.5) { foreach ($cy in 7.5, 10.5) {
            $g.FillRectangle($t, [single]($cx * $px), [single]($cy * $px), [single](2.5 * $px), [single](2 * $px)) } }
    } else {
        # Translucent frame panel
        $panel = New-RoundedRect (36 * $f) (58 * $f) (184 * $f) (150 * $f) (18 * $f)
        $g.FillPath((New-Brush 105 0 0 0), $panel)
        $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(90, 255, 255, 255), [single]([Math]::Max(1, 3 * $f)))
        $g.DrawPath($pen, $panel)
        # Title bar
        $title = New-RoundedRect (36 * $f) (58 * $f) (184 * $f) (34 * $f) (16 * $f)
        $g.FillPath((New-Brush 235 255 255 255), $title)
        $g.FillRectangle((New-Brush 235 255 255 255), [single](36 * $f), [single](76 * $f), [single](184 * $f), [single](16 * $f))
        # 3x2 item tiles
        $t = New-Brush 245 255 255 255
        foreach ($cx in 60, 110, 160) { foreach ($cy in 110, 158) {
            $tile = New-RoundedRect ($cx * $f) ($cy * $f) (36 * $f) (34 * $f) (7 * $f)
            $g.FillPath($t, $tile) } }
    }
    $g.Dispose()
    return ,$bmp
}

function Get-EntryBytes([System.Drawing.Bitmap]$bmp) {
    $s = $bmp.Width
    if ($s -ge 256) {
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        return ,$ms.ToArray()
    }
    $rect = New-Object System.Drawing.Rectangle(0, 0, $s, $s)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $stride = $data.Stride
    $raw = New-Object byte[] ($stride * $s)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $raw, 0, $raw.Length)
    $bmp.UnlockBits($data)
    $maskStride = [int]([Math]::Floor(($s + 31) / 32) * 4)
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    # BITMAPINFOHEADER (height doubled: XOR + AND masks)
    $bw.Write([int]40); $bw.Write([int]$s); $bw.Write([int]($s * 2)); $bw.Write([int16]1); $bw.Write([int16]32)
    $bw.Write([int]0); $bw.Write([int]($s * $s * 4 + $maskStride * $s)); $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0)
    for ($y = $s - 1; $y -ge 0; $y--) { $bw.Write($raw, $y * $stride, $s * 4) }      # BGRA, bottom-up
    for ($y = $s - 1; $y -ge 0; $y--) {                                                # AND mask: 1 = transparent
        $row = New-Object byte[] $maskStride
        for ($x = 0; $x -lt $s; $x++) {
            if ($raw[$y * $stride + $x * 4 + 3] -eq 0) {
                $i = [int][Math]::Floor($x / 8)
                $row[$i] = [byte]($row[$i] -bor (0x80 -shr ($x % 8)))
            }
        }
        $bw.Write($row)
    }
    $bw.Flush()
    return ,$ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$entries = @()
foreach ($s in $sizes) { $entries += ,(Get-EntryBytes (Render-Icon $s)) }

$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter($out)
$w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $len = $entries[$i].Length
    $dim = if ($s -ge 256) { 0 } else { $s }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([int16]1); $w.Write([int16]32); $w.Write([int]$len); $w.Write([int]$offset)
    $offset += $len
}
foreach ($e in $entries) { $w.Write($e) }
$w.Flush()
$full = [System.IO.Path]::GetFullPath($OutFile)
[System.IO.File]::WriteAllBytes($full, $out.ToArray())
Write-Host "Wrote $full ($($out.Length) bytes)"
