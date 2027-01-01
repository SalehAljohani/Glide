# Checks that the Windows taskbar and its strip of the screen come back however Glide ends, and what it costs.
# Quit any running Glide first: only one dock can run, and this test only ever kills the one it starts itself.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-taskbar-restore.ps1 [-Dir <folder with Glide.exe>]
param([string]$Dir = (Split-Path $PSScriptRoot))
$ErrorActionPreference = 'Stop'
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] static extern bool SystemParametersInfo(uint a, uint p, ref RECT r, uint f);
  [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
  static W() { SetProcessDPIAware(); }
  // "1 1 | l,t,r,b": whether each Explorer taskbar is visible, then the work area of the main screen
  public static string State() {
    string s = "";
    foreach (string c in new[] { "Shell_TrayWnd", "Shell_SecondaryTrayWnd" })
      for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, c, null)) != IntPtr.Zero;) {
        uint pid; GetWindowThreadProcessId(h, out pid);
        try { if (System.Diagnostics.Process.GetProcessById((int)pid).ProcessName.ToLower() == "explorer") s += IsWindowVisible(h) ? "1 " : "0 "; } catch {}
      }
    RECT r = new RECT(); SystemParametersInfo(0x30, 0, ref r, 0);
    return s + "| " + r.L + "," + r.T + "," + r.R + "," + r.B;
  }
  public static void Rescue(int l, int t, int r, int b) {
    foreach (string c in new[] { "Shell_TrayWnd", "Shell_SecondaryTrayWnd" })
      for (IntPtr h = IntPtr.Zero; (h = FindWindowEx(IntPtr.Zero, h, c, null)) != IntPtr.Zero;) ShowWindow(h, 8);
    RECT x = new RECT { L = l, T = t, R = r, B = b }; SystemParametersInfo(0x2F, 1, ref x, 2);
  }
}
'@
if (Get-Process Glide -ErrorAction SilentlyContinue) { throw 'Glide is already running: quit it first.' }
$exe = Join-Path $Dir 'Glide.exe'
$normal = [W]::State()
if ($normal -notmatch '1' -or $normal -match '^(1 )*0') { throw "The taskbar is not showing to begin with: $normal" }
"without Glide: $normal"

function Wait-State([scriptblock]$ok, $ms = 5000) {   # how long until the state is right, or -1
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $ms) { if (& $ok ([W]::State())) { return $sw.ElapsedMilliseconds }; Start-Sleep -Milliseconds 10 }
    -1
}
function Start-Dock {
    $p = Start-Process $exe -PassThru
    $ms = Wait-State { param($s) $s -match '^(0 )+\|' }
    if ($ms -lt 0) { throw 'Glide did not hide the taskbar' }
    $script:starts += $ms
    Start-Sleep -Seconds 3   # past the start-up peek
    $p
}
function Stats($label, $p) {
    $p.Refresh(); $c0 = $p.TotalProcessorTime.TotalMilliseconds; Start-Sleep -Seconds 10; $p.Refresh()
    '{0}: cpu {1} ms in 10 s | private {2:N2} MB | ws {3:N2} MB | handles {4} | threads {5}' -f $label,
        ($p.TotalProcessorTime.TotalMilliseconds - $c0), ($p.PrivateMemorySize64 / 1MB), ($p.WorkingSet64 / 1MB), $p.HandleCount, $p.Threads.Count
}
$res = @()
$starts = @()   # ms from launch to the taskbar being hidden
$dock = $null
function Check($name, [scriptblock]$end) {
    $script:dock = Start-Dock
    $during = [W]::State()
    & $end $script:dock
    $ms = Wait-State { param($s) $s -eq $normal }
    Start-Sleep -Milliseconds 1500
    $after = [W]::State()   # still right once Explorer has settled
    $left = @(Get-Process Glide, GlideGuard -ErrorAction SilentlyContinue).Count
    $script:res += [pscustomobject]@{ ended_by = $name; pass = ($ms -ge 0 -and $after -eq $normal -and $left -eq 0)
        restored_ms = $ms; during = $during; after = $after; processes_left = $left }
    if ($after -ne $normal) { $n = ($normal -split '\| ')[1] -split ','; [W]::Rescue($n[0], $n[1], $n[2], $n[3]); Start-Sleep -Seconds 1 }
}
try {
    Check 'quit'         { & $exe --quit }
    Check 'kill'         { param($p) Stop-Process -Id $p.Id -Force }
    Check 'kill tree'    { param($p) taskkill /F /T /PID $p.Id | Out-Null }
    Check 'kill by name' { taskkill /F /IM Glide.exe | Out-Null }

    # Killed and started again at once: the old guard must not bring the taskbar back over the new dock.
    $dock = Start-Dock
    Stop-Process -Id $dock.Id -Force
    $dock = Start-Dock
    $s = [W]::State()
    $guards = @(Get-Process GlideGuard -ErrorAction SilentlyContinue)
    $res += [pscustomobject]@{ ended_by = 'kill + restart'; pass = ($s -match '^(0 )+\|' -and $guards.Count -eq 1)
        restored_ms = ''; during = $s; after = ''; processes_left = '' }
    Start-Sleep -Seconds 3
    Stats 'Glide, hidden' $dock
    foreach ($g in $guards) { Stats 'GlideGuard' $g }
    & $exe --quit
    if ((Wait-State { param($s) $s -eq $normal }) -lt 0) { $res += [pscustomobject]@{ ended_by = 'quit after restart'; pass = $false } }
} finally {
    if ($dock -and -not $dock.HasExited) { Start-Sleep -Seconds 2; if (-not $dock.HasExited) { Stop-Process -Id $dock.Id -Force; Start-Sleep -Seconds 1 } }
    if ([W]::State() -ne $normal) { $n = ($normal -split '\| ')[1] -split ','; [W]::Rescue($n[0], $n[1], $n[2], $n[3]) }
}
'start-up, launch to taskbar hidden: {0} ms' -f ($starts -join ', ')
$res | Format-List | Out-String
$failed = $res.pass -contains $false
'RESULT: ' + $(if ($failed) { 'FAIL' } else { 'PASS' })
exit [int]$failed
