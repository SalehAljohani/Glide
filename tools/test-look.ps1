# Opens the appearance panel and clicks through it: every choice must apply at once and be saved, and the panel must
# stay open and keep its place. Takes screenshots of the themes with -Out. Closes a running Glide first (start it again
# afterwards); your own settings file is put back at the end. Leave the mouse alone while it runs (about a minute).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-look.ps1 -Exe .\Glide.exe [-Out <folder for PNGs>]
param([Parameter(Mandatory)][string]$Exe, [string]$Out)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class D {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; public override string ToString() { return L + "," + T + "," + R + "," + B; } }
  public delegate bool MonProc(IntPtr m, IntPtr dc, ref RECT r, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonProc p, IntPtr l);
  [DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr m, int type, out uint x, out uint y);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static List<RECT> Screens = new List<RECT>(); public static List<double> Scales = new List<double>();
  public static void RealPixels() { SetThreadDpiAwarenessContext(new IntPtr(-4)); }   // per thread, so call it before measuring
  public static void ReadScreens() {
    RealPixels();
    EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, delegate(IntPtr m, IntPtr dc, ref RECT r, IntPtr l) {
      uint x, y; Screens.Add(r); Scales.Add(GetDpiForMonitor(m, 0, out x, out y) == 0 ? x / 96.0 : 1); return true; }, IntPtr.Zero);
  }
  public static RECT Rect(IntPtr h) { RealPixels(); RECT r; GetWindowRect(h, out r); return r; }
  public static void Move(int x, int y) { RealPixels(); SetCursorPos(x, y); }
  // the glass behind the dock: of the visible ones, the one that isn't the popup's (given without its shadow)
  public static RECT Glass(IntPtr pop, int margin) {
    RECT p = Rect(pop);
    for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, "GlideGlass", null)) != IntPtr.Zero;) {
      if (!IsWindowVisible(h)) continue;
      RECT r = Rect(h);
      if (r.L != p.L + margin || r.T != p.T + margin) return r;
    }
    return new RECT();
  }
  public static void Click(IntPtr h, int x, int y) {
    RECT r = Rect(h); IntPtr l = new IntPtr(((y - r.T) << 16) | ((x - r.L) & 0xFFFF));
    PostMessage(h, 0x201, IntPtr.Zero, l); PostMessage(h, 0x202, IntPtr.Zero, l);
  }
  public static void RightClick(IntPtr h, int x, int y) {
    RECT r = Rect(h); IntPtr l = new IntPtr(((y - r.T) << 16) | ((x - r.L) & 0xFFFF));
    PostMessage(h, 0x204, IntPtr.Zero, l); PostMessage(h, 0x205, IntPtr.Zero, l);
  }
  public static void CloseMenu(IntPtr h) { PostMessage(h, 0x1F, IntPtr.Zero, IntPtr.Zero); }   // WM_CANCELMODE
}
'@
$Exe = (Resolve-Path $Exe).Path
if ($Out) { New-Item -ItemType Directory -Force $Out | Out-Null }
$dir = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'Glide'
$ini = Join-Path $dir 'glide.ini'; $keep = "$ini.test-backup"
function Quit {
    if (Get-Process Glide -ErrorAction SilentlyContinue) { & $Exe --quit }
    for ($i = 0; $i -lt 80 -and (Get-Process Glide -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
    if (Get-Process Glide -ErrorAction SilentlyContinue) { throw 'Glide did not quit' }
}
function Wait-For([scriptblock]$cond, [int]$ms) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.ElapsedMilliseconds -lt $ms) { if (& $cond) { return [int]$t.ElapsedMilliseconds }; Start-Sleep -Milliseconds 5 }
    return -1
}
$script:fails = 0
function Check([string]$what, [bool]$ok, [string]$detail) { "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what$(if ($detail) { " | $detail" })"; if (-not $ok) { $script:fails++ } }
function Shot([string]$name, $s) {
    if (-not $Out) { return }
    $bmp = New-Object System.Drawing.Bitmap ($s.R - $s.L), ($s.B - $s.T)
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($s.L, $s.T, 0, 0, $bmp.Size); $g.Dispose()
    $bmp.Save((Join-Path $Out "$name.png")); $bmp.Dispose()
}


# clicks choice $i of $n in row $row of the panel (see PaintLook), at the given size
function Pick([int]$row, [int]$i, [int]$n, [double]$z) {
    $r = [D]::Rect($script:pop); $m = [math]::Ceiling(10 * $z)
    [D]::Click($script:pop, [int]($r.L + $m + (20 + 280 * ($i + 0.5) / $n) * $z), [int]($r.T + $m + (88 + 64 * $row) * $z))
    Start-Sleep -Milliseconds 500
}
# of the dock's own material, in the strip beside the icons
function Brightness {
    $g = [D]::Glass($script:pop, [math]::Ceiling(10 * $z)); $bmp = New-Object System.Drawing.Bitmap 1, 1
    $c = [System.Drawing.Graphics]::FromImage($bmp); $c.CopyFromScreen([int]($g.L + 3 * $z), [int](($g.T + $g.B) / 2), 0, 0, $bmp.Size); $c.Dispose()
    $v = $bmp.GetPixel(0, 0).GetBrightness() * 255; $bmp.Dispose(); [int]$v
}
function Saved([string]$key) { if ([IO.File]::ReadAllText($ini) -match "(?m)^$key=(.*?)\s*$") { $Matches[1] } }
function Open-Panel {
    & $Exe --appearance
    Check 'the panel opens' ((Wait-For { [D]::IsWindowVisible($script:pop) } 3000) -ge 0)
    $r = [D]::Rect($script:pop); [D]::Move(($r.L + $r.R) / 2, $r.T + 30); Start-Sleep -Milliseconds 500   # the pointer keeps it open
}

[D]::ReadScreens()
Quit
if (Test-Path $keep) { throw "$keep is left from an earlier run: check it and move it back first" }
New-Item -ItemType Directory -Force $dir | Out-Null
$had = Test-Path $ini
if ($had) { Copy-Item $ini $keep }
$s = [D]::Screens[0]; $z = [D]::Scales[0]
try {
    $base = if ($had) { [IO.File]::ReadAllText($ini) } else { "[Dock]`r`nVersion=2`r`n" }
    $base = $base -replace '(?m)^(Edge|Size|Material|Accent|Font|Theme)=.*\r?\n', ''
    [IO.File]::WriteAllText($ini, ([regex]'\[Dock\]\r?\n').Replace($base, "[Dock]`r`nEdge=Right`r`nSize=100`r`n", 1), [Text.Encoding]::Unicode)
    $p = Start-Process $Exe -PassThru
    if ((Wait-For { ($script:pop = [D]::FindWindow('GlidePop', [NullString]::Value)) -ne [IntPtr]::Zero } 10000) -lt 0) { throw 'Glide did not start' }
    Start-Sleep -Seconds 2
    Open-Panel
    $k = 0
    foreach ($mat in 'Glass', 'Frosted', 'Solid') {
        Pick 0 $k 3 $z; $k++
        Check "material $mat is saved" ((Saved 'Material') -eq $mat)
        foreach ($c in 1, 2) { Pick 1 $c 3 $z; Check "$mat, colours $c are saved" ((Saved 'Theme') -eq "$c"); $b = Brightness; Check "$mat, colours $c show on the dock" ($(if ($c -eq 1) { $b -lt 120 } else { $b -gt 150 })) "brightness $b"; Shot "$mat-$(('', 'dark', 'light')[$c])" $s }
    }
    Pick 2 2 4 $z; Check 'accent is saved' ((Saved 'Accent') -eq 'Amber'); Shot 'Solid-light-amber' $s
    Pick 1 1 3 $z; Pick 0 0 3 $z
    Pick 3 3 5 $z
    $g = [D]::Glass($script:pop, [math]::Ceiling(13 * $z)); $w = $g.R - $g.L
    Check 'size is saved' ((Saved 'Size') -eq '130')
    Check 'size changes the dock' ([math]::Abs($w - 68 * $z) -le 3) "$w px wide"
    Check 'the panel is still open' ([D]::IsWindowVisible($script:pop))
    Shot 'Glass-dark-130' $s
    Pick 3 1 5 (1.3 * $z); Check 'size goes back' ((Saved 'Size') -eq '100')
    Pick 4 1 4 $z; $f = Saved 'Font'; Check 'a font can be picked' ([bool]$f) $f; Shot 'Glass-dark-font' $s
    Pick 4 0 4 $z; Check 'and the Windows one again' (-not (Saved 'Font'))
    # the other panels and the menu, in the same look
    $dock = [D]::FindWindow('GlideDock', [NullString]::Value)
    $g = [D]::Glass($script:pop, [math]::Ceiling(10 * $z)); $x = [int](($g.L + $g.R) / 2)
    [D]::Move($x, $g.B - 158 * $z); [D]::Click($dock, $x, $g.B - 158 * $z); Start-Sleep -Milliseconds 600
    Check 'the control centre opens' ([D]::IsWindowVisible($script:pop)); Shot 'Panel-control' $s
    [D]::Move($x, $g.B - 303 * $z); [D]::Click($dock, $x, $g.B - 303 * $z); Start-Sleep -Milliseconds 600
    Shot 'Panel-folder' $s
    [D]::Move($x, $g.B - 360 * $z); Start-Sleep -Milliseconds 1200; Shot 'Panel-windows' $s
    [D]::RightClick($dock, $x, $g.B - 360 * $z); Start-Sleep -Milliseconds 800
    $menu = [D]::FindWindow('#32768', [NullString]::Value)
    Check 'the right-click menu opens' ([D]::IsWindowVisible($menu)); Shot 'Menu' $s
    [D]::CloseMenu($dock); Start-Sleep -Milliseconds 400
    Open-Panel
    Pick 5 3 4 $z; Start-Sleep -Milliseconds 500; $g = [D]::Glass($script:pop, [math]::Ceiling(10 * $z))
    Check 'position moves the dock' ((Saved 'Edge') -eq 'Bottom' -and $s.B - $g.B -eq [math]::Round(8 * $z)) "dock $g"
    Shot 'Glass-dark-bottom' $s
    [D]::Move(($s.L + $s.R) / 2, $s.T + 200)
    Check 'the dock hides afterwards' ((Wait-For { -not [D]::IsWindowVisible($script:pop) -and -not [D]::IsWindowVisible([D]::FindWindow('GlideDock', [NullString]::Value)) } 8000) -ge 0)
    Start-Sleep -Seconds 2; $p.Refresh(); $c0 = $p.TotalProcessorTime.TotalMilliseconds
    Start-Sleep -Seconds 5; $p.Refresh(); $cpu = $p.TotalProcessorTime.TotalMilliseconds - $c0
    Check 'no CPU while hidden' ($cpu -le 30) ('{0:N0} ms in 5 s | private {1:N1} MB | handles {2}' -f $cpu, ($p.PrivateMemorySize64 / 1MB), $p.HandleCount)
} finally {
    Quit
    if ($had) { Move-Item $keep $ini -Force } else { Remove-Item $ini -ErrorAction SilentlyContinue }
}
"RESULT: $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' })"
if ($script:fails) { exit 1 }
