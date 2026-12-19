# Dev helper: closes the running Glide, rebuilds it and starts the new build.
$root = Split-Path $PSScriptRoot
if (Get-Process Glide -ErrorAction SilentlyContinue) {
    & "$root\Glide.exe" --quit
    for ($i = 0; $i -lt 50 -and (Get-Process Glide -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
}
cmd /c "`"$root\build.cmd`"" | Select-String -Pattern 'error'
if ($LASTEXITCODE) { Write-Host "build failed ($LASTEXITCODE)"; exit 1 }
Start-Process "$root\Glide.exe"
Write-Host 'Glide restarted'
