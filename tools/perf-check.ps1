# Starts a Glide.exe, shows and hides the dock, and checks what the project promises: ~0 CPU while hidden, no RAM,
# handle or thread growth, a quick show, and a clean quit. With -Base it runs that build first and also fails if
# -Exe is clearly heavier. Used by .github/workflows/check.yml on every pull request; also works on a PC, where it
# closes the running Glide first (start it again afterwards). Uses the settings of the user who runs it.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\perf-check.ps1 -Exe .\Glide.exe [-Base <main's Glide.exe>]
param([Parameter(Mandatory)][string]$Exe, [string]$Base, [int]$Cycles = 30)
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class P {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern int GetGuiResources(IntPtr p, int flags);
}
'@
function Wait-For([scriptblock]$cond, [int]$ms) {
    $t = [Diagnostics.Stopwatch]::StartNew()
    while ($t.ElapsedMilliseconds -lt $ms) { if (& $cond) { return [int]$t.ElapsedMilliseconds }; Start-Sleep -Milliseconds 2 }
    return -1
}
function Stop-Dock([string]$exe) {
    if (-not (Get-Process Glide -ErrorAction SilentlyContinue)) { return 0 }
    & $exe --quit
    Wait-For { -not (Get-Process Glide -ErrorAction SilentlyContinue) } 8000
}
function Measure-Dock([string]$exe) {
    if ((Stop-Dock $exe) -lt 0) { throw 'The running Glide did not quit' }
    [void][P]::SetCursorPos(200, 200)
    $p = Start-Process $exe -PassThru
    $script:dock = [IntPtr]::Zero
    if ((Wait-For { ($script:dock = [P]::FindWindow('GlideDock', [NullString]::Value)) -ne [IntPtr]::Zero } 10000) -lt 0) { throw "$exe did not start" }
    $visible = { [P]::IsWindowVisible($script:dock) }; $hidden = { -not [P]::IsWindowVisible($script:dock) }
    [void](Wait-For $visible 5000)
    if ((Wait-For $hidden 10000) -lt 0) { throw 'The dock never hid after its start-up peek' }
    $toggle = { [void][P]::PostMessage($script:dock, 0x0312, [IntPtr]1, [IntPtr]::Zero) }   # WM_HOTKEY: same path as Win+`
    $times = @()
    $cycle = {
        & $toggle; $ms = Wait-For $visible 3000
        if ($ms -lt 0) { throw 'The dock did not show' }
        Start-Sleep -Milliseconds 350
        & $toggle
        if ((Wait-For $hidden 3000) -lt 0) { throw 'The dock did not hide' }
        $ms
    }
    for ($i = 0; $i -lt 5; $i++) { [void](& $cycle) }   # warm up: fonts, icon cache, radio thread
    Start-Sleep -Seconds 5; $p.Refresh()
    $h0 = $p.HandleCount; $m0 = $p.PrivateMemorySize64
    $gdi0 = [P]::GetGuiResources($p.Handle, 0)
    for ($i = 0; $i -lt $Cycles; $i++) { $times += & $cycle }
    Start-Sleep -Seconds 5; $p.Refresh()
    $c0 = $p.TotalProcessorTime.TotalMilliseconds
    Start-Sleep -Seconds 10; $p.Refresh()
    $r = [ordered]@{
        'CPU while hidden (ms per 10 s)' = [int]($p.TotalProcessorTime.TotalMilliseconds - $c0)
        'Private memory (MB)' = [math]::Round($p.PrivateMemorySize64 / 1MB, 1)
        'Memory growth over cycles (MB)' = [math]::Round(($p.PrivateMemorySize64 - $m0) / 1MB, 1)
        'Handles' = $p.HandleCount
        'Handle growth over cycles' = $p.HandleCount - $h0
        'GDI growth over cycles' = [P]::GetGuiResources($p.Handle, 0) - $gdi0
        'Threads' = $p.Threads.Count
        'Show time, median (ms)' = ($times | Sort-Object)[[int][math]::Floor($times.Count / 2)]
        'Exe size (KB)' = [int]((Get-Item $exe).Length / 1KB)
    }
    $r['Quit time (ms)'] = Stop-Dock $exe
    $r
}

$Exe = (Resolve-Path $Exe).Path
$b = if ($Base) { Measure-Dock (Resolve-Path $Base).Path }
$n = Measure-Dock $Exe
$fail = @()
if ($n['CPU while hidden (ms per 10 s)'] -gt 50) { $fail += 'uses CPU while hidden' }
if ($n['Memory growth over cycles (MB)'] -gt 2) { $fail += 'memory grows' }
if ($n['Handle growth over cycles'] -gt 30) { $fail += 'handles grow' }
if ($n['GDI growth over cycles'] -gt 5) { $fail += 'GDI objects grow' }
if ($n['Quit time (ms)'] -lt 0) { $fail += 'does not quit' }
if ($b) {
    if ($n['Private memory (MB)'] -gt $b['Private memory (MB)'] + 2) { $fail += 'uses more memory than the base' }
    if ($n['Handles'] -gt $b['Handles'] + 40) { $fail += 'uses more handles than the base' }
    if ($n['Threads'] -gt $b['Threads'] + 3) { $fail += 'uses more threads than the base' }
    if ($n['Show time, median (ms)'] -gt $b['Show time, median (ms)'] + 30) { $fail += 'shows slower than the base' }
}
$rows = @("| | $(if ($b) { 'base | ' })this build |", "|---|$(if ($b) { '---|' })---|")
foreach ($k in $n.Keys) { $rows += "| $k | $(if ($b) { "$($b[$k]) | " })$($n[$k]) |" }
$rows += ''
$rows += if ($fail) { "**FAIL:** $($fail -join ', ')" } else { '**PASS**' }
$rows
if ($env:GITHUB_STEP_SUMMARY) { $rows | Out-File $env:GITHUB_STEP_SUMMARY -Append -Encoding utf8 }
if ($fail) { exit 1 }
