param(
    [string]$Api = "http://127.0.0.1:8000",
    [string]$Ws = "ws://127.0.0.1:8000/ws/live?kinds=imu",
    [double]$Interval = 2.0,
    [switch]$Led,
    [switch]$Verbose,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"
$Demo = Split-Path -Parent $PSScriptRoot
$Venv = Join-Path $Demo ".venv"
$Python = Join-Path $Venv "Scripts\python.exe"

if (-not (Test-Path $Python)) {
    Write-Host "Creating host virtual environment in $Venv"
    python -m venv $Venv
    & $Python -m pip install --quiet --upgrade pip
    & $Python -m pip install --quiet -r (Join-Path $Demo "tools\host-requirements.txt")
}

$activityArgs = @(
    (Join-Path $Demo "tools\activity.py"),
    "--api", $Api,
    "--ws", $Ws,
    "--interval", "$Interval"
)

if ($Led) { $activityArgs += "--led" }
if ($Verbose) { $activityArgs += "--verbose" }
if ($DryRun) { $activityArgs += "--dry-run" }

& $Python @activityArgs
