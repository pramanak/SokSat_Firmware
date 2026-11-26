#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BACKUP_DIR="$DIR/backups"
STAMP="$(date +%Y%m%d-%H%M%S)"

mkdir -p "$BACKUP_DIR"

echo "Backing up human-demo volumes to $BACKUP_DIR"

docker run --rm \
    -v human-demo-influx-data:/data:ro \
    -v "$BACKUP_DIR":/backup \
    alpine sh -c "tar czf /backup/influx-$STAMP.tgz -C /data ."

docker run --rm \
    -v human-demo-sessions:/data:ro \
    -v "$BACKUP_DIR":/backup \
    alpine sh -c "tar czf /backup/sessions-$STAMP.tgz -C /data ."

echo "Created:"
ls -lh "$BACKUP_DIR"/*-"$STAMP".tgz
