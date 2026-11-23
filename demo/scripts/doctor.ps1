$ErrorActionPreference = "Continue"

$Demo = Split-Path -Parent $PSScriptRoot
$compose = @("compose", "--env-file", (Join-Path $Demo ".env.demo"), "-f", (Join-Path $Demo "docker-compose.yml"))
$failed = $false

function Pass([string]$Text) { Write-Host "ok:   $Text" }
function Warn([string]$Text) { Write-Host "warn: $Text" }
function Fail([string]$Text) { Write-Host "FAIL: $Text"; $script:failed = $true }

Write-Host "Human Demo doctor"
Write-Host "================="

$docker = Get-Command docker -ErrorAction SilentlyContinue
if ($docker) { Pass "docker found" } else { Fail "docker is not installed" }

docker info *> $null
if ($LASTEXITCODE -eq 0) { Pass "docker engine is running" } else { Fail "docker engine is not running" }

docker compose version *> $null
if ($LASTEXITCODE -eq 0) { Pass "docker compose available" } else { Fail "docker compose plugin is missing" }

$python = Get-Command python -ErrorAction SilentlyContinue
if ($python) { Pass "python found" } else { Fail "python is missing" }

foreach ($port in 9000, 8000, 18086) {
    $inUse = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue
    if ($inUse) { Warn "port $port is already in use" } else { Pass "port $port is free" }
}

$bluetooth = Get-PnpDevice -Class Bluetooth -ErrorAction SilentlyContinue | Where-Object { $_.Status -eq "OK" }
if ($bluetooth) { Pass "bluetooth adapter present" } else { Warn "no enabled bluetooth adapter found; use serial fallback" }

docker @compose ps --status running 2>$null | Out-Null
if ($LASTEXITCODE -eq 0) { Pass "human-demo services are running" } else { Warn "human-demo services are not running" }

try {
    Invoke-RestMethod -Uri "http://127.0.0.1:8000/api/status" -TimeoutSec 2 | Out-Null
    Pass "API /api/status is reachable"
} catch {
    Warn "API /api/status is not reachable on 127.0.0.1:8000"
}

if ($failed) {
    Write-Host ""
    Write-Host "Doctor found blocking issues."
    exit 1
}

Write-Host ""
Write-Host "No blocking issues."
