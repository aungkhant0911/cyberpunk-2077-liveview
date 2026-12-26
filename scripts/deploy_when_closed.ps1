param([int]$TimeoutSeconds = 900)
$modRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$log = Join-Path $modRoot 'build\deploy_when_closed.log'
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
while ((Get-Date) -lt $deadline) {
    $proc = Get-Process -Name Cyberpunk2077 -ErrorAction SilentlyContinue
    if (-not $proc) {
        Start-Sleep -Milliseconds 800
        & (Join-Path $PSScriptRoot 'deploy.ps1') *>> $log
        exit 0
    }
    Start-Sleep -Milliseconds 500
}
Add-Content -LiteralPath $log -Value "watcher timeout $(Get-Date -Format o)"
