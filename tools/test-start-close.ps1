# Measures how long closing Start takes to settle: press Win (Start opens and the dock comes out), press Esc,
# then poll every millisecond for when Windows cloaks Start's window (Windows' own part) and when Glide's dock
# window is hidden (Glide's part). The settle time is the later of the two. Also reports idle CPU/RAM.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-start-close.ps1 [-Runs 5]
param([int]$Runs = 5)
Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int s);
  public static bool Cloaked(IntPtr h) { int c; DwmGetWindowAttribute(h, 14, out c, 4); return c != 0; }
}
'@
[void][W]::SetProcessDPIAware()
$scr = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
function Key($vk) { [W]::keybd_event($vk, 0, 0, [IntPtr]::Zero); [W]::keybd_event($vk, 0, 2, [IntPtr]::Zero) }
function Stats($label) {
    $p = Get-Process Glide -ErrorAction Stop; $c0 = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep -Seconds 10; $p = Get-Process Glide
    '{0}: cpu {1}% | private {2:N1} MB | ws {3:N1} MB | handles {4} | threads {5}' -f $label,
        [math]::Round(($p.TotalProcessorTime.TotalMilliseconds - $c0) / (100 * [Environment]::ProcessorCount), 3),
        ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), $p.HandleCount, $p.Threads.Count
}
# Start's CoreWindow (shell flyouts don't show up in EnumWindows, FindWindowEx finds them)
$smPid = (Get-Process StartMenuExperienceHost).Id
$start = [IntPtr]::Zero
while (($h = [W]::FindWindowEx([IntPtr]::Zero, $start, 'Windows.UI.Core.CoreWindow', [NullString]::Value)) -ne [IntPtr]::Zero) {
    $start = $h; $p = 0; [void][W]::GetWindowThreadProcessId($h, [ref]$p); if ($p -eq $smPid) { break }
}

[void][W]::SetCursorPos($scr.Width / 3, $scr.Height / 2); Start-Sleep -Seconds 2
Stats 'idle before'
$dock = [W]::FindWindow('GlideDock', [NullString]::Value)
$res = @()
for ($n = 1; $n -le $Runs; $n++) {
    Key 0x5B; Start-Sleep -Milliseconds 1200
    $open = -not [W]::Cloaked($start); $dockSeen = [W]::IsWindowVisible($dock)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Key 0x1B
    $startGone = -1; $dockGone = -1
    while ($sw.ElapsedMilliseconds -lt 2000 -and ($startGone -lt 0 -or $dockGone -lt 0)) {
        $t = $sw.ElapsedMilliseconds
        if ($startGone -lt 0 -and [W]::Cloaked($start)) { $startGone = $t }
        if ($dockGone -lt 0 -and -not [W]::IsWindowVisible($dock)) { $dockGone = $t }
        Start-Sleep -Milliseconds 1
    }
    $res += [pscustomobject]@{ run = $n; start_open = $open; start_closed_ms = $startGone
        dock_hidden_ms = $(if ($dockSeen) { $dockGone } else { 'not shown' }); settled_ms = [math]::Max($startGone, $dockGone) }
    Start-Sleep -Milliseconds 800
}
$res | Format-Table -AutoSize | Out-String
$m = [int][math]::Floor($Runs / 2)
'median: Start closed {0} ms | settled {1} ms' -f ($res.start_closed_ms | Sort-Object)[$m], ($res.settled_ms | Sort-Object)[$m]
Stats 'idle after'
