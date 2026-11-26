$ErrorActionPreference = "Stop"

$Demo = Split-Path -Parent $PSScriptRoot

Write-Host "This removes the human-demo containers AND volumes:"
Write-Host "  human-demo-influx-data"
Write-Host "  human-demo-influx-config"
Write-Host "  human-demo-sessions"
Write-Host ""
$answer = Read-Host "Type 'human-demo' to continue"
if ($answer -ne "human-demo") {
    Write-Host "Aborted."
    exit 1
}

docker compose --env-file (Join-Path $Demo ".env.demo") -f (Join-Path $Demo "docker-compose.yml") down -v
Write-Host "Human Demo environment removed."
