$ErrorActionPreference = "Stop"

$Demo = Split-Path -Parent $PSScriptRoot
$compose = @("compose", "--env-file", (Join-Path $Demo ".env.demo"), "-f", (Join-Path $Demo "docker-compose.yml"))

$settings = @{}
Get-Content (Join-Path $Demo ".env.demo") | ForEach-Object {
    if ($_ -match '^([A-Za-z0-9_]+)=(.*)$') { $settings[$matches[1]] = $matches[2] }
}
$influxPort = if ($settings.ContainsKey("HUMAN_DEMO_INFLUX_PORT")) { $settings["HUMAN_DEMO_INFLUX_PORT"] } else { "18086" }
$org = if ($settings.ContainsKey("INFLUX_ORG")) { $settings["INFLUX_ORG"] } else { "human-demo" }
$token = if ($settings.ContainsKey("INFLUX_TOKEN")) { $settings["INFLUX_TOKEN"] } else { "human-demo-token" }

Write-Host "Human Demo verification"
Write-Host "======================="

Write-Host ""
Write-Host "1) API status"
$status = Invoke-RestMethod -Uri "http://127.0.0.1:8000/api/status" -TimeoutSec 3
Write-Host ($status | ConvertTo-Json -Depth 6)

Write-Host ""
Write-Host "2) API live snapshot"
$live = Invoke-RestMethod -Uri "http://127.0.0.1:8000/api/live" -TimeoutSec 3
Write-Host ($live | ConvertTo-Json -Depth 6)

Write-Host ""
Write-Host "3) recordings"
$sessions = Invoke-RestMethod -Uri "http://127.0.0.1:8000/api/sessions" -TimeoutSec 3
Write-Host ($sessions | ConvertTo-Json -Depth 6)

Write-Host ""
Write-Host "4) InfluxDB point counts"
$headers = @{
    Authorization = "Token $token"
    "Content-Type" = "application/vnd.flux"
    Accept = "application/csv"
}
$query = 'from(bucket:"human-demo") |> range(start:-10m) |> count()'
$csv = Invoke-RestMethod -Uri "http://127.0.0.1:$influxPort/api/v2/query?org=$org" -Method Post -Headers $headers -Body $query -TimeoutSec 10
Write-Host $csv

Write-Host ""
Write-Host "5) session files"
docker @compose exec -T api ls -l /data/sessions

Write-Host ""
Write-Host "6) isolation"
docker network ls --filter name=human-demo-net
docker volume ls --filter name=human-demo-

Write-Host ""
Write-Host "7) dashboard"
try {
    Invoke-WebRequest -Uri "http://127.0.0.1:8000/" -UseBasicParsing -TimeoutSec 3 | Out-Null
    Write-Host "dashboard ok"
} catch {
    Write-Host "FAIL: dashboard is not reachable"
}

Write-Host ""
Write-Host "Verification finished."
