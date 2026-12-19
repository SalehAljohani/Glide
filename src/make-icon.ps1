# Draws Glide's app icon (a glass dock on the right edge of a dark tile) and writes src\glide.ico
# with PNG frames at 16, 20, 24, 32, 40, 48, 64 and 256 px, so the tray and Start menu never scale it.
Add-Type -AssemblyName System.Drawing

function RoundPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = [Math]::Min(2 * $r, [Math]::Min($w, $h))
    $p.AddArc($x, $y, $d, $d, 180, 90); $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90); $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure(); $p
}

function Frame([int]$S) {
    $k = $S / 256.0
    $bmp = New-Object System.Drawing.Bitmap $S, $S, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'Half'
    $g.Clear([System.Drawing.Color]::Transparent)
    $m = [Math]::Max(0.5, 8 * $k)
    $bg = RoundPath $m $m ($S - 2 * $m) ($S - 2 * $m) (58 * $k)
    $grad = New-Object System.Drawing.Drawing2D.LinearGradientBrush ([System.Drawing.PointF]::new(0, 0)), ([System.Drawing.PointF]::new($S, $S)), ([System.Drawing.Color]::FromArgb(255, 64, 72, 110)), ([System.Drawing.Color]::FromArgb(255, 16, 17, 26))
    $g.FillPath($grad, $bg)
    $small = $S -lt 32
    # the dock: a frosted pill hugging the right edge
    $dx = 148 * $k; $dw = 76 * $k; $dy = 28 * $k; $dh = 200 * $k
    if ($small) { $dx = 136 * $k; $dw = 92 * $k; $dy = 24 * $k; $dh = 208 * $k }
    $dock = RoundPath $dx $dy $dw $dh (28 * $k)
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(78, 255, 255, 255))), $dock)
    if (-not $small) { $g.DrawPath((New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(120, 255, 255, 255)), ([Math]::Max(1, 3 * $k))), $dock) }
    $colors = @(@(80, 175, 255), @(255, 150, 60), @(95, 215, 135), @(175, 115, 255))
    $n = if ($small) { 3 } else { 4 }
    $th = ($dh - 2 * 16 * $k - ($n - 1) * 10 * $k) / $n
    for ($i = 0; $i -lt $n; $i++) {
        $c = $colors[$i]
        $tile = RoundPath ($dx + 13 * $k) ($dy + 16 * $k + $i * ($th + 10 * $k)) ($dw - 26 * $k) $th (10 * $k)
        $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, $c[0], $c[1], $c[2]))), $tile)
    }
    # motion streaks: it glides in from the edge
    if (-not $small) {
        $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(150, 255, 255, 255)), ([Math]::Max(1.5, 12 * $k))
        $pen.StartCap = 'Round'; $pen.EndCap = 'Round'
        $g.DrawLine($pen, 46 * $k, 100 * $k, 116 * $k, 100 * $k)
        $pen.Color = [System.Drawing.Color]::FromArgb(95, 255, 255, 255)
        $g.DrawLine($pen, 70 * $k, 136 * $k, 116 * $k, 136 * $k)
        $pen.Color = [System.Drawing.Color]::FromArgb(55, 255, 255, 255)
        $g.DrawLine($pen, 90 * $k, 172 * $k, 116 * $k, 172 * $k)
    }
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = foreach ($s in $sizes) { , (Frame $s) }
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter $out
$w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$sizes.Count)   # ICONDIR
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $b = [Byte]($sizes[$i] % 256)                                          # 256 is written as 0
    $w.Write($b); $w.Write($b); $w.Write([Byte]0); $w.Write([Byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32); $w.Write([UInt32]$frames[$i].Length); $w.Write([UInt32]$offset)
    $offset += $frames[$i].Length
}
foreach ($f in $frames) { $w.Write($f) }
[IO.File]::WriteAllBytes((Join-Path $PSScriptRoot 'glide.ico'), $out.ToArray())
