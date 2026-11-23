$ErrorActionPreference = "Stop"

$Demo = Split-Path -Parent $PSScriptRoot
$compose = @("compose", "--env-file", (Join-Path $Demo ".env.demo"), "-f", (Join-Path $Demo "docker-compose.yml"))

Write-Host "Human Demo verification"
Write-Host "======================="

Write-Host ""
Write-Host "1) ingest status"
Invoke-RestMethod -Uri "http://127.0.0.1:9101/status" -TimeoutSec 3 | ConvertTo-Json -Depth 6

Write-Host ""
Write-Host "2) InfluxDB point counts"
$query = 'from(bucket:"human-demo") |> range(start:-10m) |> count()'
docker @compose exec -T influxdb influx query $query --org human-demo --token human-demo-token --host http://localhost:8086

Write-Host ""
Write-Host "3) session files"
docker @compose exec -T ingest ls -l /data/sessions

Write-Host ""
Write-Host "4) isolation"
docker network ls --filter name=human-demo-net
docker volume ls --filter name=human-demo-

Write-Host ""
Write-Host "Verification finished."
