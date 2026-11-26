$ErrorActionPreference = "Stop"

$Demo = Split-Path -Parent $PSScriptRoot
$failed = $false

function Report([string]$Name, [bool]$Ok, [string]$Hint = "") {
    if ($Ok) {
        Write-Host "ok: $Name"
    } else {
        Write-Host "missing: $Name"
        if ($Hint) { Write-Host "  $Hint" }
        $script:failed = $true
    }
}

Write-Host "Human Demo host checks"
Write-Host "======================"

$docker = Get-Command docker -ErrorAction SilentlyContinue
Report "docker" ($null -ne $docker) "Install Docker Desktop for Windows"

if ($docker) {
    docker info *> $null
    Report "docker engine is running" ($LASTEXITCODE -eq 0) "Start Docker Desktop"
    docker compose version *> $null
    Report "docker compose" ($LASTEXITCODE -eq 0) "Update Docker Desktop"
}

$python = Get-Command python -ErrorAction SilentlyContinue
Report "python" ($null -ne $python) "Install Python 3.12 and add it to PATH"

if ($python) {
    $venv = Join-Path $Demo ".venv"
    $py = Join-Path $venv "Scripts\python.exe"
    if (-not (Test-Path $py)) {
        Write-Host "creating host virtual environment in $venv"
        python -m venv $venv
    }
    & $py -m pip install --quiet --upgrade pip
    & $py -m pip install --quiet -r (Join-Path $Demo "tools\host-requirements.txt")
    Write-Host "ok: host bridge dependencies installed"
}

if (-not $failed) {
    docker compose --env-file (Join-Path $Demo ".env.demo") -f (Join-Path $Demo "docker-compose.yml") config *> $null
    Report "docker-compose configuration" ($LASTEXITCODE -eq 0)
}

if ($failed) {
    Write-Host ""
    Write-Host "Resolve the items above, then re-run this script."
    exit 1
}

Write-Host ""
Write-Host "Ready. Start the stack with:"
Write-Host "  docker compose --env-file $Demo\.env.demo -f $Demo\docker-compose.yml up -d --build"
Write-Host "Then run the bridge:"
Write-Host "  $Demo\scripts\bridge.ps1"
