# Checks that a dock popup opened while Start is up is not hidden under Start: press Win (Start opens and the
# dock comes out), click a dock control at -X,-Y (screen pixels, e.g. the network icon), then Start must be gone,
# the popup shown and the dock still out. Also reports Glide's idle CPU/RAM.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-start-flyout.ps1 -X <x> -Y <y> -Out <folder for PNGs>
param([int]$X, [int]$Y, [string]$Out = "$env:TEMP\glide-start-test")
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
[void][W]::SetProcessDPIAware()   # real pixels
New-Item -ItemType Directory -Force $Out | Out-Null
$scr = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds

function Get-Glide { Get-Process Glide -ErrorAction Stop }
function Stats($label) {
    $p = Get-Glide; $c0 = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep -Seconds 10; $p = Get-Glide
    '{0}: cpu {1}% | private {2:N1} MB | ws {3:N1} MB | handles {4} | threads {5}' -f $label,
        [math]::Round(($p.TotalProcessorTime.TotalMilliseconds - $c0) / (100 * [Environment]::ProcessorCount), 3),
        ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), $p.HandleCount, $p.Threads.Count
}
function FgProcess {
    $pid0 = 0; [void][W]::GetWindowThreadProcessId([W]::GetForegroundWindow(), [ref]$pid0)
    (Get-Process -Id $pid0 -ErrorAction SilentlyContinue).ProcessName
}
function Shot($name) {
    $bmp = New-Object System.Drawing.Bitmap $scr.Width, $scr.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen($scr.Location, [System.Drawing.Point]::Empty, $bmp.Size); $g.Dispose()
    $bmp.Save("$Out\$name.png"); $bmp.Dispose()
}
function Key($vk) { [W]::keybd_event($vk, 0, 0, [IntPtr]::Zero); [W]::keybd_event($vk, 0, 2, [IntPtr]::Zero) }

Stats 'idle before'
Key 0x5B; Start-Sleep -Milliseconds 900                       # Win: Start opens, the dock comes out
$startUp = (FgProcess) -in 'StartMenuExperienceHost', 'SearchHost'
Shot '1-start-open'
[void][W]::SetCursorPos($X, $Y); Start-Sleep -Milliseconds 300
[W]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); [W]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 900
Shot '2-after-click'
$fg = FgProcess
$pop = [W]::FindWindow('GlidePop', [NullString]::Value)
$dock = [W]::FindWindow('GlideDock', [NullString]::Value)
$r = New-Object W+RECT; [void][W]::GetWindowRect($dock, [ref]$r)
$popUp = $pop -ne [IntPtr]::Zero -and [W]::IsWindowVisible($pop)
$dockOut = $r.L -lt $scr.Right - 20
"Start open after Win: $startUp | foreground after click: $fg | popup shown: $popUp | dock out: $dockOut"
Key 0x1B; Start-Sleep -Milliseconds 300                       # tidy up
[void][W]::SetCursorPos($scr.Width / 2, $scr.Height / 2); Start-Sleep -Seconds 3
Stats 'idle after'
$ok = $startUp -and $fg -ne 'StartMenuExperienceHost' -and $fg -ne 'SearchHost' -and $popUp -and $dockOut
"RESULT: " + $(if ($ok) { 'PASS (Start closed, popup on screen, dock stayed)' } else { 'FAIL' })
"PNGs in $Out"
