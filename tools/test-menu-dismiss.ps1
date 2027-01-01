# Checks that the dock's right-click menu never gets stuck: opens it at -X,-Y (screen pixels, e.g. the dock's
# Start icon) with and without Start, the notification centre and Quick Settings open, then dismisses it with an
# outside click, Win and Alt+Tab. Each time the menu must open with the flyout gone, and then close. Also reports
# Glide's idle CPU/RAM. Clicks land on -OutX,-OutY: pick a harmless spot such as empty desktop.
# Needs the dock on the right edge (Glide > Position).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-menu-dismiss.ps1 -X <x> -Y <y> -OutX <x> -OutY <y>
param([int]$X, [int]$Y, [int]$OutX, [int]$OutY, [string]$Out = "$env:TEMP\glide-menu-test")
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class M {
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int x, y; }
  [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(PT p);
  public static uint PidAt(int x, int y) { PT p; p.x = x; p.y = y; uint id; GetWindowThreadProcessId(WindowFromPoint(p), out id); return id; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public static bool MenuUp(uint pid) {
    IntPtr h = IntPtr.Zero;
    while ((h = FindWindowEx(IntPtr.Zero, h, "#32768", null)) != IntPtr.Zero) {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p == pid && IsWindowVisible(h)) return true;
    }
    return false;
  }
}
'@
[void][M]::SetProcessDPIAware()   # real pixels
New-Item -ItemType Directory -Force $Out | Out-Null
$scr = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$glide = [uint32](Get-Process Glide -ErrorAction Stop).Id
$outPid = [M]::PidAt($OutX, $OutY)
$flyouts = 'StartMenuExperienceHost', 'SearchHost', 'ShellExperienceHost', 'ShellHost'

function Stats($label) {
    $p = Get-Process -Id $glide; $c0 = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep -Seconds 10; $p = Get-Process -Id $glide
    '{0}: cpu {1}% | private {2:N1} MB | ws {3:N1} MB | handles {4} | threads {5}' -f $label,
        [math]::Round(($p.TotalProcessorTime.TotalMilliseconds - $c0) / (100 * [Environment]::ProcessorCount), 3),
        ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), $p.HandleCount, $p.Threads.Count
}
function Fg {
    $id = 0; [void][M]::GetWindowThreadProcessId([M]::GetForegroundWindow(), [ref]$id)
    (Get-Process -Id $id -ErrorAction SilentlyContinue).ProcessName
}
function Shot($name) {
    $bmp = New-Object System.Drawing.Bitmap $scr.Width, $scr.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($scr.Location, [System.Drawing.Point]::Empty, $bmp.Size); $g.Dispose()
    $bmp.Save("$Out\$name.png"); $bmp.Dispose()
}
function Keys([int[]]$vk) {
    foreach ($k in $vk) { [M]::keybd_event($k, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 30 }
    [array]::Reverse($vk)
    foreach ($k in $vk) { [M]::keybd_event($k, 0, 2, [IntPtr]::Zero) }
}
function Click($px, $py, [switch]$Right) {
    [void][M]::SetCursorPos($px, $py); Start-Sleep -Milliseconds 250
    # never click somebody else's window: right-clicks must hit the dock, left-clicks the window that was at -OutX,-OutY
    $at = [M]::PidAt($px, $py)
    if ($at -ne $(if ($Right) { $glide } else { $outPid })) { $script:missed = (Get-Process -Id $at -ErrorAction SilentlyContinue).ProcessName; return }
    $d = if ($Right) { 8 } else { 2 }
    [M]::mouse_event($d, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 30; [M]::mouse_event($d * 2, 0, 0, 0, [IntPtr]::Zero)
}
function Wait-Menu([bool]$up, $ms) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.ElapsedMilliseconds -lt $ms) { if ([M]::MenuUp($glide) -eq $up) { return $t.ElapsedMilliseconds }; Start-Sleep -Milliseconds 10 }
    return -1
}

Stats 'idle before'
$fails = 0
$open = [ordered]@{ 'plain' = $null; 'start' = @(0x5B); 'notifications' = @(0x5B, 0x4E); 'quick settings' = @(0x5B, 0x41) }
$close = [ordered]@{ 'click' = $null; 'win' = @(0x5B); 'alt+tab' = @(0x12, 0x09) }
foreach ($o in $open.Keys) { foreach ($c in $close.Keys) {
    $missed = $null
    if ($open[$o]) { Keys $open[$o]; Start-Sleep -Milliseconds 700 }
    [void][M]::SetCursorPos($scr.Right - 1, $Y)   # screen edge: the dock comes out
    Start-Sleep -Milliseconds 1000
    $before = Fg
    Click $X $Y -Right
    $up = Wait-Menu $true 1500
    Start-Sleep -Milliseconds 500
    $stays = [M]::MenuUp($glide); $fg = Fg
    if ($c -eq 'click') { Shot ($o -replace ' ', '-') }
    if ($close[$c]) { Keys $close[$c] } else { Click $OutX $OutY }
    $down = Wait-Menu $false 1500
    $ok = $up -ge 0 -and $stays -and $fg -notin $flyouts -and $down -ge 0
    if (-not $ok) { $fails++ }
    '{0,-14} -> {1,-8} {2} | before: {3} | menu up {4} ms, stays {5}, foreground {6} | closed {7} ms{8}' -f $o, $c, $(if ($ok) { 'ok  ' } else { 'FAIL' }), $before, $up, $stays, $fg, $down, $(if ($missed) { " | click skipped, $missed was there" })
    # tidy up: close whatever is still open, then let the dock hide
    Start-Sleep -Milliseconds 500
    if ((Fg) -in $flyouts) { Keys @(0x1B); Start-Sleep -Milliseconds 400 }
    if ([M]::MenuUp($glide)) { Click $X $Y -Right; Start-Sleep -Milliseconds 300; Keys @(0x1B); Start-Sleep -Milliseconds 300 }
    [void][M]::SetCursorPos($scr.Width / 2, $scr.Height / 2); Start-Sleep -Milliseconds 1500
} }
Stats 'idle after'
"RESULT: " + $(if ($fails) { "FAIL ($fails)" } else { 'PASS' })
"PNGs in $Out"
