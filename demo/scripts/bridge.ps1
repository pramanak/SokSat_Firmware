param(
    [ValidateSet("ble", "serial", "replay")]
    [string]$Transport = "ble",
    [string]$TcpHost = "127.0.0.1",
    [int]$TcpPort = 9000,
    [string]$SerialPort = "",
    [string]$ReplayFile = "",
    [string]$StatusPort = "9100",
    [switch]$Scale,
    [string]$ScaleName = "ESP32-SCALE"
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

$bridgeArgs = @(
    (Join-Path $Demo "tools\bridge.py"),
    "--transport", $Transport,
    "--tcp-host", $TcpHost,
    "--tcp-port", "$TcpPort",
    "--status-port", $StatusPort
)

if ($SerialPort) { $bridgeArgs += @("--serial-port", $SerialPort) }
if ($ReplayFile) { $bridgeArgs += @("--replay-file", $ReplayFile) }
if ($Scale) { $bridgeArgs += @("--scale", "--scale-name", $ScaleName) }

& $Python @bridgeArgs
