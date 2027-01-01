# Checks the attention notch shown on the screen edge while the dock is hidden: it must pulse, then disappear
# (OLED-safe), and Glide must go back to 0% CPU. Run with the dock hidden and the mouse away from the edge. Needs the
# dock on the right edge (Glide > Position).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-notch.ps1 -Out <folder for PNGs>
param([string]$Out = "$env:TEMP\glide-notch-test")
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct FLASHWINFO { public uint cbSize; public IntPtr hwnd; public uint dwFlags, uCount, dwTimeout; }
  [DllImport("user32.dll")] public static extern bool FlashWindowEx(ref FLASHWINFO f);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern uint RegisterWindowMessage(string s);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
[void][W]::SetProcessDPIAware()   # capture real pixels
New-Item -ItemType Directory -Force $Out | Out-Null
$scr = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$stripW = 40

function Get-Glide { Get-Process Glide -ErrorAction Stop }
function Measure-Cpu($sec) {
    $p = Get-Glide; $c0 = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep -Seconds $sec
    $p = Get-Glide; [math]::Round(($p.TotalProcessorTime.TotalMilliseconds - $c0) / ($sec * 10 * [Environment]::ProcessorCount), 3)
}
function Stats($label) {
    $p = Get-Glide
    '{0}: cpu {1}% | private {2:N1} MB | ws {3:N1} MB | handles {4} | threads {5}' -f $label, (Measure-Cpu 10),
        ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), $p.HandleCount, $p.Threads.Count
}
# Captures the right edge strip and counts orange pixels (the notch colour) in it.
function Shot($name) {
    $bmp = New-Object System.Drawing.Bitmap $stripW, $scr.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($scr.Right - $stripW, $scr.Top, 0, 0, $bmp.Size); $g.Dispose()
    $n = 0
    for ($y = 0; $y -lt $bmp.Height; $y += 2) { for ($x = $stripW - 14; $x -lt $stripW; $x++) {
        $c = $bmp.GetPixel($x, $y); if ($c.R -gt 180 -and $c.G -gt 90 -and $c.G -lt 200 -and $c.B -lt 110) { $n++ } } }
    $bmp.Save("$Out\$name.png"); $bmp.Dispose()
    $n
}

Stats 'idle before'
$f = New-Object System.Windows.Forms.Form
$f.Text = 'Glide notch test'; $f.ShowInTaskbar = $true; $f.Show(); $f.WindowState = 'Minimized'
[System.Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 500
$fi = New-Object W+FLASHWINFO
$fi.cbSize = [Runtime.InteropServices.Marshal]::SizeOf($fi); $fi.hwnd = $f.Handle; $fi.dwFlags = 3 -bor 12  # ALL | TIMERNOFG
[void][W]::FlashWindowEx([ref]$fi)
# Windows does not always report a flash from a script window, so also hand Glide the shell hook message itself.
$dock = [W]::FindWindow('GlideDock', [NullString]::Value)
[void][W]::PostMessage($dock, [W]::RegisterWindowMessage('SHELLHOOK'), [IntPtr]0x8006, $f.Handle)  # HSHELL_FLASH
$t0 = Get-Date
$res = [ordered]@{}
foreach ($at in 0.7, 2.1, 3.5, 5.0, 8.0) {
    while (((Get-Date) - $t0).TotalSeconds -lt $at) { [System.Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 10 }
    $res["t$at"] = Shot ("notch-{0:0.0}s" -f $at)
}
$res.GetEnumerator() | % { "orange pixels at $($_.Key)s: $($_.Value)" }
Stats 'after notch, window still flashing'
$f.Close()
$ok = $res['t0.7'] -gt 0 -and $res['t5'] -eq 0 -and $res['t8'] -eq 0
"RESULT: " + $(if ($ok) { 'PASS (notch pulsed, then disappeared)' } else { 'FAIL' })
"PNGs in $Out"
