$ErrorActionPreference = "Stop"

$Demo = Split-Path -Parent $PSScriptRoot
$BackupDir = Join-Path $Demo "backups"
$Stamp = Get-Date -Format "yyyyMMdd-HHmmss"

New-Item -ItemType Directory -Force $BackupDir | Out-Null

Write-Host "Backing up human-demo volumes to $BackupDir"

docker run --rm `
    -v human-demo-influx-data:/data:ro `
    -v "${BackupDir}:/backup" `
    alpine sh -c "tar czf /backup/influx-$Stamp.tgz -C /data ."

docker run --rm `
    -v human-demo-sessions:/data:ro `
    -v "${BackupDir}:/backup" `
    alpine sh -c "tar czf /backup/sessions-$Stamp.tgz -C /data ."

Get-ChildItem (Join-Path $BackupDir "*-$Stamp.tgz") | Format-Table Name, Length
