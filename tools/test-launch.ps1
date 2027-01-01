# Checks what happens when a pinned app is clicked: it opens, its window comes in front of the app in use, and it gets
# the same rights as the desktop (an elevated Glide must not pass its own on). Uses real mouse clicks on a dock with
# its own pins, so leave the mouse alone while it runs (about a minute). Closes a running Glide first (start it again
# afterwards); your own settings file is put back at the end.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-launch.ps1 -Exe .\Glide.exe [-Out <folder for PNGs of failures>]
param([Parameter(Mandatory)][string]$Exe, [int]$Clicks = 3, [string]$Out)
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class L {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] struct MOUSEINPUT { public int dx, dy; public uint data, flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public MOUSEINPUT m; }
  [DllImport("user32.dll", SetLastError=true)] static extern uint SendInput(uint n, INPUT[] i, int size);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint a, bool b, uint pid);
  [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
  [DllImport("advapi32.dll")] static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
  [DllImport("advapi32.dll")] static extern bool GetTokenInformation(IntPtr t, int c, out int v, int n, out int got);
  static void Real() { SetThreadDpiAwarenessContext(new IntPtr(-4)); }   // per thread, so before every measurement
  public static RECT Rect(IntPtr h) { Real(); RECT r; GetWindowRect(h, out r); return r; }
  public static double Scale(IntPtr h) { Real(); return GetDpiForWindow(h) / 96.0; }
  public static RECT Glass() {
    for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, "GlideGlass", null)) != IntPtr.Zero;) if (IsWindowVisible(h)) return Rect(h);
    return new RECT();
  }
  public static void Move(int x, int y) { Real(); SetCursorPos(x, y); }
  public static bool Click(int x, int y) {
    Move(x, y); System.Threading.Thread.Sleep(250);
    INPUT[] i = new INPUT[1]; i[0].m.flags = 2; uint n = SendInput(1, i, Marshal.SizeOf(typeof(INPUT)));
    System.Threading.Thread.Sleep(60); i[0].m.flags = 4; return n + SendInput(1, i, Marshal.SizeOf(typeof(INPUT))) == 2;
  }
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(PT p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
  public static string At(int x, int y) { Real(); PT p; p.X = x; p.Y = y; var b = new System.Text.StringBuilder(99); IntPtr h = WindowFromPoint(p); GetClassName(h, b, 99); return b + " of process " + Pid(h); }
  public static uint Pid(IntPtr h) { uint p; GetWindowThreadProcessId(h, out p); return p; }
  public static string Rights(uint pid) {
    IntPtr p = OpenProcess(0x1000, false, pid), t; int v, n; string s = "unknown";
    if (p == IntPtr.Zero) return s;
    if (OpenProcessToken(p, 8, out t)) { if (GetTokenInformation(t, 20, out v, 4, out n)) s = v != 0 ? "admin" : "normal"; CloseHandle(t); }
    CloseHandle(p); return s;
  }
}
'@
$Exe = (Resolve-Path $Exe).Path
$dir = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'Glide'
$ini = Join-Path $dir 'glide.ini'; $keep = "$ini.test-backup"
$tmp = Join-Path ([IO.Path]::GetTempPath()) 'glide-launch-test'
function Quit {
    if (Get-Process Glide -ErrorAction SilentlyContinue) { & $Exe --quit }
    for ($i = 0; $i -lt 80 -and (Get-Process Glide -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
    if (Get-Process Glide -ErrorAction SilentlyContinue) { throw 'Glide did not quit' }
}
function Wait-For([scriptblock]$cond, [int]$ms) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.ElapsedMilliseconds -lt $ms) { if (& $cond) { return [int]$t.ElapsedMilliseconds }; Start-Sleep -Milliseconds 20 }
    return -1
}
$script:fails = 0
function Shot([string]$name) {
    if (-not $Out) { return }
    New-Item -ItemType Directory -Force $Out | Out-Null
    $s = [Windows.Forms.Screen]::PrimaryScreen.Bounds; $bmp = New-Object Drawing.Bitmap $s.Width, $s.Height
    $g = [Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($s.X, $s.Y, 0, 0, $bmp.Size); $g.Dispose()
    $bmp.Save((Join-Path $Out "$name.png")); $m = New-Object IO.MemoryStream; $bmp.Save($m, [Drawing.Imaging.ImageFormat]::Jpeg); "IMG $name $([Convert]::ToBase64String($m.ToArray()))"; $bmp.Dispose()
}
function Check([string]$what, [bool]$ok, [string]$detail) { "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what$(if ($detail) { " | $detail" })"; if (-not $ok) { $script:fails++ } }

$shell = [L]::FindWindow('Shell_TrayWnd', [NullString]::Value)
if ($shell -eq [IntPtr]::Zero) { throw 'Explorer is not running on this desktop' }
$desktop = [L]::Rights([L]::Pid($shell))
Quit
if (Test-Path $keep) { throw "$keep is left from an earlier run: check it and move it back first" }
New-Item -ItemType Directory -Force $dir, $tmp | Out-Null
$had = Test-Path $ini
if ($had) { Move-Item $ini $keep }
$mine = @(); $other = $null
try {
    # one pinned program, and one shortcut that passes an argument
    $note = Join-Path $tmp 'glide-argument.txt'; Set-Content $note 'test'
    $lnk = Join-Path $tmp 'Note.lnk'
    $s = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk); $s.TargetPath = "$env:windir\System32\notepad.exe"; $s.Arguments = "`"$note`""; $s.Save()
    $pins = @(@{ Path = "$env:windir\System32\charmap.exe"; App = 'charmap' }, @{ Path = $lnk; App = 'notepad'; Title = 'glide-argument' })
    $text = "[Dock]`r`nVersion=1`r`nEdge=Right`r`nIconSize=44`r`n[Pins]`r`nCount=$($pins.Count)`r`n"
    for ($i = 0; $i -lt $pins.Count; $i++) { $text += "Pin$($i + 1)=$($pins[$i].Path)`r`n" }
    [IO.File]::WriteAllText($ini, $text, [Text.Encoding]::Unicode)
    $g = Start-Process $Exe -PassThru
    $script:dock = [IntPtr]::Zero
    if ((Wait-For { ($script:dock = [L]::FindWindow('GlideDock', [NullString]::Value)) -ne [IntPtr]::Zero } 10000) -lt 0) { throw 'Glide did not start' }
    $visible = { [L]::IsWindowVisible($script:dock) }; $hidden = { -not [L]::IsWindowVisible($script:dock) }
    "Glide runs as $([L]::Rights($g.Id)), the desktop as $desktop"
    # the app in use: a window of its own process, brought to the front with a real click
    $other = Start-Process mmc.exe -PassThru
    if ((Wait-For { $other.Refresh(); $other.MainWindowHandle -ne 0 } 15000) -lt 0) { throw 'The app in use did not open' }
    for ($i = 0; $i -lt $pins.Count; $i++) {
        $pin = $pins[$i]
        for ($n = 1; $n -le $Clicks; $n++) {
            $name = "$([IO.Path]::GetFileName($pin.Path)), click $n"
            $r = [L]::Rect($other.MainWindowHandle)
            if (-not [L]::Click([int](($r.L + $r.R) / 2), $r.T + 12)) { throw 'Windows did not take the mouse click' }
            $front = (Wait-For { [L]::Pid([L]::GetForegroundWindow()) -eq $other.Id } 2000) -ge 0
            [void](Wait-For $hidden 10000)
            $old = @(Get-Process $pin.App -ErrorAction SilentlyContinue | ForEach-Object Id)
            $scr = [Windows.Forms.Screen]::PrimaryScreen.Bounds
            [L]::Move($scr.Right - 1, [int]($scr.Height / 2))
            if ((Wait-For $visible 3000) -lt 0) { Check "$name`: the dock shows" $false; continue }
            Start-Sleep -Milliseconds 500
            # Start is first, then the pins: 12 px padding, 44 px icons 11 px apart
            $d = [L]::Glass(); $z = [L]::Scale($script:dock)
            $x = [int](($d.L + $d.R) / 2); $y = [int]($d.T + (12 + ($i + 1) * 55 + 22) * $z)
            "DBG under pointer: $([L]::At($x, $y)); glide $($g.Id)"; Shot 'before'; $all = @(Get-Process | ForEach-Object Id)
            $sent = [L]::Click($x, $y)
            $script:p = $null
            $opened = Wait-For { $script:p = Get-Process $pin.App -ErrorAction SilentlyContinue | Where-Object { $old -notcontains $_.Id } | Select-Object -First 1; $null -ne $script:p } 8000
            Check "$name`: opens" ($front -and $sent -and $opened -ge 0) "$opened ms, other app in front before: $front"
            if (-not $script:p) { Shot "$($pin.App)-$n"; "DBG new: $((Get-Process | Where-Object { $all -notcontains $_.Id } | ForEach-Object Name) -join ',') front: $((Get-Process -Id ([L]::Pid([L]::GetForegroundWindow()))).Name) exists: $(Test-Path $pin.Path)"; "     clicked $x,$y on the dock at $($d.L),$($d.T),$($d.R),$($d.B)"; continue }
            $mine += $script:p
            $ms = Wait-For { [L]::Pid([L]::GetForegroundWindow()) -eq $script:p.Id } 4000
            Check "$name`: comes to the front" ($ms -ge 0) "$ms ms"
            $rights = [L]::Rights($script:p.Id)
            Check "$name`: has the desktop's rights" ($rights -eq $desktop) $rights
            if ($pin.Title) { $script:p.Refresh(); Check "$name`: gets its argument" ($script:p.MainWindowTitle -like "*$($pin.Title)*") $script:p.MainWindowTitle }
            Stop-Process -Id $script:p.Id
            [void]$script:p.WaitForExit(3000)
            Start-Sleep -Milliseconds 500
        }
    }
} finally {
    $mine + $other | Where-Object { $_ -and -not $_.HasExited } | Stop-Process -ErrorAction SilentlyContinue
    Quit
    Remove-Item $ini -ErrorAction SilentlyContinue
    if ($had) { Move-Item $keep $ini }
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
"RESULT: $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' })"
if ($script:fails) { exit 1 }
