# Checks how Glide reads and writes its settings file: an old icon size becomes the size of everything once, a size
# typed in later is kept, and pins survive a save. Starts and quits Glide; your own settings file is put back afterwards.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-settings.ps1 -Exe .\Glide.exe
param([Parameter(Mandatory)][string]$Exe)
$Exe = (Resolve-Path $Exe).Path
$dir = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'Glide'
$ini = Join-Path $dir 'glide.ini'; $keep = "$ini.test-backup"
function Quit {
    if (Get-Process Glide -ErrorAction SilentlyContinue) { & $Exe --quit }
    for ($i = 0; $i -lt 80 -and (Get-Process Glide -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
    if (Get-Process Glide -ErrorAction SilentlyContinue) { throw 'Glide did not quit' }
}
# starts Glide with this settings text, quits it and returns the settings file it leaves
function Run([string]$text) {
    [IO.File]::WriteAllText($ini, $text, [Text.Encoding]::Unicode)
    Start-Process $Exe; Start-Sleep -Seconds 3
    if (-not (Get-Process Glide -ErrorAction SilentlyContinue)) { throw 'Glide is not running' }
    Quit
    [IO.File]::ReadAllText($ini)
}
$script:fails = 0
function Check([string]$what, [bool]$ok) { "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what"; if (-not $ok) { $script:fails++ } }

Quit
if (Test-Path $keep) { throw "$keep is left from an earlier run: check it and move it back first" }
New-Item -ItemType Directory -Force $dir | Out-Null
$had = Test-Path $ini
if ($had) { Move-Item $ini $keep }
try {
    $r = Run "[Dock]`r`nIconSize=48`r`n[Pins]`r`nCount=0`r`n"
    Check 'an old menu size moves to the new one' ($r -match '(?m)^Size=115\s*$' -and $r -notmatch 'IconSize')
    $r = Run ($r -replace 'Size=115', 'Size=90')
    Check 'a size typed in later is kept' ($r -match '(?m)^Size=90\s*$')
    $r = Run "[Dock]`r`nVersion=1`r`nIconSize=36`r`n[Pins]`r`nCount=0`r`n"
    Check 'the old small size is the new normal one' ($r -match '(?m)^Size=100\s*$')
    $r = Run "[Dock]`r`nVersion=1`r`n"   # no pins yet: Glide imports them and saves everything
    $n = if ($r -match '(?m)^Count=(\d+)\s*$') { [int]$Matches[1] } else { -1 }
    Check 'pins are saved, as many as the count says' ($n -ge 1 -and ([regex]::Matches($r, '(?m)^Pin\d+=.+$')).Count -eq $n)
    Check 'other settings are kept when pins are saved' ($r -match '(?m)^Version=2\s*$' -and $r -match '(?m)^HideDelay=')
} finally {
    Quit
    Remove-Item $ini -ErrorAction SilentlyContinue
    if ($had) { Move-Item $keep $ini }
}
"RESULT: $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' })"
if ($script:fails) { exit 1 }
