#!/bin/bash
set -euo pipefail

# Change to workspace infrastructure directory.
if [ -n "${BUILD_WORKSPACE_DIRECTORY:-}" ]; then
  cd "${BUILD_WORKSPACE_DIRECTORY}/infrastructure"
else
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "${SCRIPT_DIR}"
fi

# Run OpenBao as the host user so bind-mounted data and keys stay writable.
export BAO_UID="${BAO_UID:-$(id -u)}"
export BAO_GID="${BAO_GID:-$(id -g)}"

# Recreate the container with the newly loaded image.
exec docker compose -f docker-compose.yml restart "$@"
