#!/usr/bin/env bash
set -euo pipefail

# Always run Mosquitto from this script's directory so relative paths in
# mosquitto.conf (certs/ca.crt, certs/server.crt, certs/server.key, aclfile)
# cannot accidentally resolve against an older/different folder.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

if [[ ! -f "certs/server.crt" || ! -f "certs/server.key" || ! -f "certs/ca.crt" ]]; then
  echo "Error: Missing certificates in $SCRIPT_DIR/certs/." >&2
  echo "Run: cd \"$SCRIPT_DIR\" && ./generate_certs.sh <BROKER_LAN_IP>" >&2
  exit 1
fi

echo "Starting v3 mTLS Mosquitto broker from: $SCRIPT_DIR"
exec mosquitto -c mosquitto.conf -v
