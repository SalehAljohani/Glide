# Checks the dock on all four screen edges and on every screen: pushing the pointer against the edge brings it out
# there, it sits centred against that edge, it never slides over a neighbouring screen, its popups open beside it on
# the same screen, and it uses no CPU once hidden. Closes a running Glide first (start it again afterwards); your own
# settings file is put back at the end. Leave the mouse alone while it runs (about 15 seconds per edge and screen).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-position.ps1 -Exe .\Glide.exe [-Out <folder for PNGs>]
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
  // the glass behind the dock: the first visible one (the other belongs to popups)
  public static RECT Glass() {
    for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, "GlideGlass", null)) != IntPtr.Zero;) if (IsWindowVisible(h)) return Rect(h);
    return new RECT();
  }
  public static void Click(IntPtr h, int x, int y) {
    RECT r = Rect(h); IntPtr l = new IntPtr(((y - r.T) << 16) | ((x - r.L) & 0xFFFF));
    PostMessage(h, 0x201, IntPtr.Zero, l); PostMessage(h, 0x202, IntPtr.Zero, l);
  }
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

[D]::ReadScreens()
Quit
if (Test-Path $keep) { throw "$keep is left from an earlier run: check it and move it back first" }
New-Item -ItemType Directory -Force $dir | Out-Null
$had = Test-Path $ini
if ($had) { Copy-Item $ini $keep }
$base = if ($had) { [IO.File]::ReadAllText($ini) } else { "[Dock]`r`nVersion=2`r`n" }
$base = $base -replace '(?m)^(Edge|AllScreens|IconSize|Size|ShowDelay)=.*\r?\n', ''
try {
    foreach ($edge in 'Left', 'Right', 'Top', 'Bottom') {
        $text = ([regex]'\[Dock\]\r?\n').Replace($base, "[Dock]`r`nEdge=$edge`r`nSize=100`r`n", 1)
        [IO.File]::WriteAllText($ini, $text, [Text.Encoding]::Unicode)
        $mid = [D]::Screens[0]
        [D]::Move(($mid.L + $mid.R) / 2, ($mid.T + $mid.B) / 2)
        $p = Start-Process $Exe -PassThru
        $script:dock = [IntPtr]::Zero
        if ((Wait-For { ($script:dock = [D]::FindWindow('GlideDock', [NullString]::Value)) -ne [IntPtr]::Zero } 10000) -lt 0) { throw 'Glide did not start' }
        $visible = { [D]::IsWindowVisible($script:dock) }; $hidden = { -not [D]::IsWindowVisible($script:dock) }
        [void](Wait-For $visible 5000); [void](Wait-For $hidden 10000)
        $column = $edge -in 'Left', 'Right'
        for ($k = 0; $k -lt [D]::Screens.Count; $k++) {
            $s = [D]::Screens[$k]; $z = [D]::Scales[$k]; $name = "$edge, screen $($k + 1)"
            $cx = [int](($s.L + $s.R) / 2); $cy = [int](($s.T + $s.B) / 2)
            [D]::Move($cx, $cy); Start-Sleep -Milliseconds 200
            switch ($edge) { 'Left' { [D]::Move($s.L, $cy) } 'Right' { [D]::Move($s.R - 1, $cy) } 'Top' { [D]::Move($cx, $s.T) } 'Bottom' { [D]::Move($cx, $s.B - 1) } }
            $ms = Wait-For $visible 2000
            # while it slides, nothing may show on another screen
            $stray = $null; $t = [Diagnostics.Stopwatch]::StartNew()
            while ($t.ElapsedMilliseconds -lt 600) {
                $g = [D]::Glass()
                for ($j = 0; $j -lt [D]::Screens.Count; $j++) {
                    $o = [D]::Screens[$j]
                    if ($j -ne $k -and $g.L -lt $o.R -and $g.R -gt $o.L -and $g.T -lt $o.B -and $g.B -gt $o.T) { $stray = "$g" }
                }
            }
            $g = [D]::Glass()
            $gap = switch ($edge) { 'Left' { $g.L - $s.L } 'Right' { $s.R - $g.R } 'Top' { $g.T - $s.T } 'Bottom' { $s.B - $g.B } }
            $off = if ($column) { ($g.T + $g.B) / 2 - $cy } else { ($g.L + $g.R) / 2 - $cx }
            Check "$name`: pushing the edge shows the dock" ($ms -ge 0) "$ms ms"
            Check "$name`: sits against the edge, centred" ([math]::Abs($gap - 8 * $z) -le 1 -and [math]::Abs($off) -le 1) "dock $g"
            Check "$name`: inside its screen" ($g.L -ge $s.L -and $g.T -ge $s.T -and $g.R -le $s.R -and $g.B -le $s.B)
            Check "$name`: never slides over another screen" (-not $stray) $stray
            Shot "$edge-$($k + 1)-dock" $s
            # click the background-apps control, next to the clock at the end of the dock
            if ($column) { [D]::Click($script:dock, ($g.L + $g.R) / 2, $g.B - 70 * $z) } else { [D]::Click($script:dock, $g.R - 96 * $z, ($g.T + $g.B) / 2) }
            $pop = [D]::FindWindow('GlidePop', [NullString]::Value)
            $up = Wait-For { [D]::IsWindowVisible($pop) } 1000
            Start-Sleep -Milliseconds 300   # it slides into place
            $r = [D]::Rect($pop)
            $m = [int][math]::Ceiling(10 * $z); $r.L += $m; $r.T += $m; $r.R -= $m; $r.B -= $m   # without the room for its shadow
            Shot "$edge-$($k + 1)-popup" $s
            $beside = switch ($edge) { 'Left' { $r.L - $g.R } 'Right' { $g.L - $r.R } 'Top' { $r.T - $g.B } 'Bottom' { $g.T - $r.B } }
            Check "$name`: popup opens beside the dock, on the same screen" ($up -ge 0 -and [math]::Abs($beside - 8 * $z) -le 1 -and
                $r.L -ge $s.L -and $r.T -ge $s.T -and $r.R -le $s.R -and $r.B -le $s.B) "popup $r"
            [D]::Move($cx, $cy)
            Check "$name`: hides again" ((Wait-For $hidden 4000) -ge 0)
        }
        Start-Sleep -Seconds 2; $p.Refresh(); $c0 = $p.TotalProcessorTime.TotalMilliseconds
        Start-Sleep -Seconds 5; $p.Refresh(); $cpu = $p.TotalProcessorTime.TotalMilliseconds - $c0
        Check "$edge`: no CPU while hidden" ($cpu -le 30) ('{0:N0} ms in 5 s | private {1:N1} MB | handles {2} | threads {3}' -f $cpu, ($p.PrivateMemorySize64 / 1MB), $p.HandleCount, $p.Threads.Count)
        Quit
    }
} finally {
    Quit
    if ($had) { Move-Item $keep $ini -Force } else { Remove-Item $ini -ErrorAction SilentlyContinue }
}
"RESULT: $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' })"
if ($script:fails) { exit 1 }
