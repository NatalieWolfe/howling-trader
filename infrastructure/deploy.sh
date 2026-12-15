#!/bin/bash
set -euo pipefail

if [ -n "${BUILD_WORKSPACE_DIRECTORY:-}" ]; then
  cd "${BUILD_WORKSPACE_DIRECTORY}/infrastructure"
else
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "${SCRIPT_DIR}"
fi

if [ ! -f ".env" ]; then
  echo "ERROR: infrastructure/.env does not exist. Copy infrastructure/env.example to infrastructure/.env first." >&2
  exit 1
fi

export BAO_UID="${BAO_UID:-$(id -u)}"
export BAO_GID="${BAO_GID:-$(id -g)}"

/bin/bash ./bao-bootstrap.sh
exec docker compose -f docker-compose.yml up -d --build --remove-orphans "$@"
