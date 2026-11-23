param(
    [switch]$Local
)

$ErrorActionPreference = "Stop"
$Demo = Split-Path -Parent $PSScriptRoot

if ($Local) {
    $Venv = Join-Path $Demo ".venv"
    $Python = Join-Path $Venv "Scripts\python.exe"
    if (-not (Test-Path $Python)) {
        python -m venv $Venv
    }
    & $Python (Join-Path $Demo "tools\receiver.py") @args
    exit $LASTEXITCODE
}

docker compose --env-file (Join-Path $Demo ".env.demo") -f (Join-Path $Demo "docker-compose.yml") up -d --build
