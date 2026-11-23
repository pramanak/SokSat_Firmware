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
Write-Host "1) ingest status"
$status = Invoke-RestMethod -Uri "http://127.0.0.1:9101/status" -TimeoutSec 3
Write-Host ($status | ConvertTo-Json -Depth 6)

Write-Host ""
Write-Host "2) InfluxDB point counts"
$headers = @{
    Authorization = "Token $token"
    "Content-Type" = "application/vnd.flux"
    Accept = "application/csv"
}
$query = 'from(bucket:"human-demo") |> range(start:-10m) |> count()'
$csv = Invoke-RestMethod -Uri "http://127.0.0.1:$influxPort/api/v2/query?org=$org" -Method Post -Headers $headers -Body $query -TimeoutSec 10
Write-Host $csv

Write-Host ""
Write-Host "3) session files"
docker @compose exec -T ingest ls -l /data/sessions

Write-Host ""
Write-Host "4) isolation"
docker network ls --filter name=human-demo-net
docker volume ls --filter name=human-demo-

Write-Host ""
Write-Host "Verification finished."
