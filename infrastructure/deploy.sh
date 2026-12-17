#!/bin/bash
set -euo pipefail

# Change to workspace infrastructure directory so relative paths match docker-compose.yml.
if [ -n "${BUILD_WORKSPACE_DIRECTORY:-}" ]; then
  cd "${BUILD_WORKSPACE_DIRECTORY}/infrastructure"
else
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "${SCRIPT_DIR}"
fi

# Require local secrets file before bootstrapping OpenBao and starting services.
if [ ! -f ".env" ]; then
  echo "ERROR: infrastructure/.env does not exist. Copy infrastructure/env.example to infrastructure/.env first." >&2
  exit 1
fi

# Run OpenBao as the host user so bind-mounted data and keys stay readable/writable.
export BAO_UID="${BAO_UID:-$(id -u)}"
export BAO_GID="${BAO_GID:-$(id -g)}"

# Initialize/reconcile persistent OpenBao secrets, policies, and AppRole credentials.
/bin/bash ./bao-bootstrap.sh
# Start or update the core Compose stack in detached mode, removing obsolete containers.
exec docker compose -f docker-compose.yml up -d --build --remove-orphans "$@"
