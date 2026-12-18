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

# Execute docker compose up, forwarding any additional command-line arguments.
# Local secrets (SCHWAB_API_KEY, SCHWAB_API_SECRET, TELEGRAM_BOT_TOKEN,
# TELEGRAM_CHAT_ID, NAMECHEAP_API_KEY, NAMECHEAP_USER) can be provided via
# environment variables or infrastructure/.env (see infrastructure/env.example).
exec docker compose -f docker-compose.yml up --build --force-recreate "$@"
