# Pictures of a dock on a colourful test window, for judging the prototype's looks. -Front puts that window in use.
param([string]$Exe, [string]$Name, [string]$Options = '', [string]$Out = 'shots')
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class U { [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow(); }
'@
New-Item -ItemType Directory -Force $Out | Out-Null
$s = [Windows.Forms.Screen]::PrimaryScreen.Bounds
$img = New-Object Drawing.Bitmap $s.Width, $s.Height; $g = [Drawing.Graphics]::FromImage($img)
$g.TextRenderingHint = 'AntiAlias'; $br = New-Object Drawing.Drawing2D.LinearGradientBrush $s, ([Drawing.Color]::Orange), ([Drawing.Color]::MediumSlateBlue), 60; $g.FillRectangle($br, $s)
$g.SmoothingMode = 'AntiAlias'
foreach ($b in @(620, 40, 300, 'Gold'), @(760, 330, 380, 'DeepPink'), @(480, 520, 360, 'DeepSkyBlue'), @(880, 20, 200, 'SpringGreen'), @(120, 560, 300, 'White')) { $g.FillEllipse((New-Object Drawing.SolidBrush ([Drawing.Color]::FromName($b[3]))), $b[0], $b[1], $b[2], $b[2]) }
for ($i = 0; $i -lt 12; $i++) { $g.DrawString(('Text behind the glass ' * 9), (New-Object Drawing.Font 'Segoe UI', 14), [Drawing.Brushes]::Black, 0, $i * 68 + 14) }
$f = New-Object Windows.Forms.Form; $f.FormBorderStyle = 'None'; $f.StartPosition = 'Manual'; $f.Bounds = $s; $f.BackgroundImage = $img; $f.Show(); $f.Activate()
[void][U]::SetCursorPos(200, 200)
$env:GLIDE_PROTOTYPE = $Options
$p = Start-Process $Exe -PassThru
function Pump([int]$ms) { $t = [Diagnostics.Stopwatch]::StartNew(); while ($t.ElapsedMilliseconds -lt $ms) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 15 } }
Pump 5000   # the start-up peek is over
$d = [U]::FindWindow('GlideDock', [NullString]::Value); if ($d -eq [IntPtr]::Zero) { throw "$Name did not start" }
[void][U]::SetForegroundWindow($f.Handle); Pump 300
[void][U]::PostMessage($d, 0x0312, [IntPtr]1, [IntPtr]::Zero); Pump 1000
$shot = New-Object Drawing.Bitmap $s.Width, $s.Height; $q = [Drawing.Graphics]::FromImage($shot); $q.CopyFromScreen(0, 0, 0, 0, $shot.Size)
"$Name | test window in front: $([U]::GetForegroundWindow() -eq $f.Handle) | screen $($s.Width)x$($s.Height)"
$c = if ($Options -match 'bottom') { New-Object Drawing.Rectangle 100, ($s.Height - 130), ($s.Width - 200), 130 } else { New-Object Drawing.Rectangle ($s.Width - 200), 0, 200, $s.Height }
$crop = $shot.Clone($c, $shot.PixelFormat); $crop.Save("$((Resolve-Path $Out).Path)\$Name.png")
$m = New-Object IO.MemoryStream; $crop.Save($m, [Drawing.Imaging.ImageFormat]::Png); "IMG $Name $([Convert]::ToBase64String($m.ToArray()))"
& $Exe --quit; Pump 1500; if (-not $p.HasExited) { Stop-Process $p -Force }; $f.Close()
