# Checks that Start, Quick Settings and notifications open clear of the dock when it shares the Windows taskbar's edge:
# notes where Windows puts each one without Glide, then starts Glide on that edge and opens each one twice. The dock must
# come out with Start, and each flyout must keep the gap from the dock that it had from the taskbar.
# Presses Win, Win+A, Win+N and Esc, so leave the PC alone while it runs. Closes a running Glide first (start it again
# afterwards); your own settings file is put back at the end.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-flyouts.ps1 -Exe .\Glide.exe [-Out <folder for PNGs>]
param([Parameter(Mandatory)][string]$Exe, [string]$Out)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class F {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; public override string ToString() { return L + "," + T + "," + R + "," + B; } }
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] static extern int GetSystemMetrics(int i);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] static extern void keybd_event(byte k, byte s, uint f, IntPtr e);
  public static RECT Rect(IntPtr h) { RECT r; GetWindowRect(h, out r); return r; }
  public static RECT Screen() { return new RECT { R = GetSystemMetrics(0), B = GetSystemMetrics(1) }; }
  public static RECT Glass() {
    for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, "GlideGlass", null)) != IntPtr.Zero;) if (IsWindowVisible(h)) return Rect(h);
    return new RECT();
  }
  [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static void Toggle(IntPtr dock) { PostMessage(dock, 0x312, new IntPtr(1), IntPtr.Zero); }   // WM_HOTKEY: same path as Win+`
  // Start takes the keyboard focus in the search box's window, which is not the one you see, so look its own window up
  public static IntPtr StartWindow() {
    for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, "Windows.UI.Core.CoreWindow", null)) != IntPtr.Zero;) {
      uint id; GetWindowThreadProcessId(h, out id);
      try { if (System.Diagnostics.Process.GetProcessById((int)id).ProcessName == "StartMenuExperienceHost") return h; } catch (ArgumentException) {}
    }
    return IntPtr.Zero;
  }
  public static void Keys(params byte[] k) {
    foreach (byte b in k) keybd_event(b, 0, 0, IntPtr.Zero);
    for (int i = k.Length - 1; i >= 0; i--) keybd_event(k[i], 0, 2, IntPtr.Zero);
  }
}
'@
[void][F]::SetProcessDPIAware()
$Exe = (Resolve-Path $Exe).Path
if ($Out) { New-Item -ItemType Directory -Force $Out | Out-Null }
$ini = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'Glide\glide.ini'; $keep = "$ini.test-backup"
$hosts = 'StartMenuExperienceHost', 'SearchHost', 'ShellExperienceHost', 'ShellHost'
function Quit {
    if (Get-Process Glide -ErrorAction SilentlyContinue) { & $Exe --quit }
    for ($i = 0; $i -lt 80 -and (Get-Process Glide -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
    if (Get-Process Glide -ErrorAction SilentlyContinue) { throw 'Glide did not quit' }
}
function Shot([string]$name) {
    if (-not $Out) { return }
    $bmp = New-Object System.Drawing.Bitmap $s.R, $s.B
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.CopyFromScreen(0, 0, 0, 0, $bmp.Size); $g.Dispose()
    $bmp.Save((Join-Path $Out "$name.png")); $bmp.Dispose()
}
# opens a flyout, returns its window's rectangle and the dock's, and closes it again
function Open-Flyout([byte[]]$keys, [string]$name) {
    [F]::Keys($keys); Start-Sleep -Milliseconds 1800
    $h = [F]::GetForegroundWindow(); $id = 0; [void][F]::GetWindowThreadProcessId($h, [ref]$id)
    $proc = (Get-Process -Id $id -ErrorAction SilentlyContinue).ProcessName
    if ($proc -in $hosts -and $keys.Count -eq 1) { $h = [F]::StartWindow() }
    $r = [pscustomobject]@{ Proc = $proc; Rect = [F]::Rect($h); Dock = [F]::Glass() }
    Shot $name
    if ($proc -in $hosts) { [F]::Keys(0x1B) }
    Start-Sleep -Milliseconds 1200
    $r
}
# how far a rectangle's side is from the screen edge e
function Depth($r, [string]$e) { switch ($e) { 'Left' { $r.L } 'Right' { $s.R - $r.R } 'Top' { $r.T } 'Bottom' { $s.B - $r.B } } }
$script:fails = 0
function Check([string]$what, [bool]$ok, [string]$detail) { "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what | $detail"; if (-not $ok) { $script:fails++ } }

$s = [F]::Screen()
Quit
if (Test-Path $keep) { throw "$keep is left from an earlier run: check it and move it back first" }
New-Item -ItemType Directory -Force (Split-Path $ini) | Out-Null
$had = Test-Path $ini
if ($had) { Copy-Item $ini $keep }
try {
    Start-Sleep -Seconds 1
    $tb = [F]::Rect([F]::FindWindow('Shell_TrayWnd', [NullString]::Value))
    $column = ($tb.B - $tb.T) -gt ($tb.R - $tb.L)
    $edge = if ($column) { if ($tb.L -gt $s.R / 2) { 'Right' } else { 'Left' } } else { if ($tb.T -gt $s.B / 2) { 'Bottom' } else { 'Top' } }
    $bar = if ($column) { $tb.R - $tb.L } else { $tb.B - $tb.T }
    "Windows $([Environment]::OSVersion.Version), screen $s, taskbar $tb ($edge)"
    [void][F]::SetCursorPos($s.R / 2, $s.B / 3)
    $fly = [ordered]@{ 'Start' = @(0x5B); 'Quick Settings' = @(0x5B, 0x41); 'Notifications' = @(0x5B, 0x4E) }
    $plain = @{}
    foreach ($k in $fly.Keys) {
        $plain[$k] = Open-Flyout $fly[$k] "$k-plain"
        "without Glide: $k opens as $($plain[$k].Proc) at $($plain[$k].Rect)"
    }
    $text = if ($had) { [IO.File]::ReadAllText($ini) -replace '(?m)^Edge=.*\r?\n', '' } else { "[Dock]`r`nVersion=1`r`n" }
    [IO.File]::WriteAllText($ini, ([regex]'\[Dock\]\r?\n').Replace($text, "[Dock]`r`nEdge=$edge`r`n", 1), [Text.Encoding]::Unicode)
    Start-Process $Exe; Start-Sleep -Seconds 5
    foreach ($run in 1, 2) { foreach ($k in $fly.Keys) {
        if ($plain[$k].Proc -notin $hosts) { if ($run -eq 1) { "skip $k`: this Windows does not open it" }; continue }
        # Quick Settings and notifications only move while the dock is out: bring it out first, as a user clicking it would
        $dock = [F]::FindWindow('GlideDock', [NullString]::Value)
        if ($k -ne 'Start') { [F]::Toggle($dock); Start-Sleep -Milliseconds 700 }
        $r = Open-Flyout $fly[$k] "$k-glide-$run"
        $deep = if ($column) { $r.Dock.R - $r.Dock.L } else { $r.Dock.B - $r.Dock.T }
        $reach = (Depth $r.Dock $edge) + $deep
        $want = (Depth $plain[$k].Rect $edge) - $bar; $gap = (Depth $r.Rect $edge) - $reach
        Check "$k, open $run`: the dock is out and the flyout keeps its gap" ($r.Proc -in $hosts -and $deep -gt 0 -and [math]::Abs($gap - $want) -le 1) "$($r.Proc) $($r.Rect) | dock $($r.Dock) | gap $gap, from the taskbar $want"
        # put the dock away again, unless it left with the flyout
        if ([F]::IsWindowVisible($dock)) { [F]::Toggle($dock) }
        Start-Sleep -Milliseconds 800
    } }
} finally {
    Quit
    if ($had) { Move-Item $keep $ini -Force } else { Remove-Item $ini -ErrorAction SilentlyContinue }
}
"RESULT: $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' })"
if ($script:fails) { exit 1 }
