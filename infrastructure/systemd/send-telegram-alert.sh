#!/bin/bash
set -euo pipefail

UNIT_NAME="${1:?Usage: send-telegram-alert.sh <unit-name>}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENV_FILE="${SCRIPT_DIR}/../.env"
source "${SCRIPT_DIR}/../env-file.sh"

if [ -z "${TELEGRAM_BOT_TOKEN:-}" ]; then
  TELEGRAM_BOT_TOKEN="$(read_env_var "TELEGRAM_BOT_TOKEN" "${ENV_FILE}")"
fi
if [ -z "${TELEGRAM_CHAT_ID:-}" ]; then
  TELEGRAM_CHAT_ID="$(read_env_var "TELEGRAM_CHAT_ID" "${ENV_FILE}")"
fi

if [ -z "${TELEGRAM_BOT_TOKEN:-}" ] || [ -z "${TELEGRAM_CHAT_ID:-}" ]; then
  echo "ERROR: TELEGRAM_BOT_TOKEN and TELEGRAM_CHAT_ID are required in ${ENV_FILE}." >&2
  exit 1
fi

HOST_NAME="$(hostname 2>/dev/null || echo "unknown-host")"
LOGS="$(journalctl --user -u "${UNIT_NAME}" -n 40 --no-pager 2>&1 || true)"

HEADER="ALERT: systemd unit ${UNIT_NAME} failed on ${HOST_NAME}"
if [ -n "${LOGS}" ]; then
  FULL_TEXT="${HEADER}"$'\n\n'"${LOGS}"
else
  FULL_TEXT="${HEADER}"$'\n\n'"(no journalctl output available)"
fi

if [ "${#FULL_TEXT}" -gt 4096 ]; then
  PREFIX="${HEADER}"$'\n\n...\n'
  REMAINING=$((4096 - ${#PREFIX}))
  if [ "${REMAINING}" -gt 0 ]; then
    TAIL_LOGS="${LOGS: -${REMAINING}}"
    MESSAGE="${PREFIX}${TAIL_LOGS}"
  else
    MESSAGE="${FULL_TEXT:0:4096}"
  fi
else
  MESSAGE="${FULL_TEXT}"
fi

if command -v jq >/dev/null 2>&1; then
  PAYLOAD="$(jq -n --arg chat_id "${TELEGRAM_CHAT_ID}" --arg text "${MESSAGE}" \
    '{chat_id: $chat_id, text: $text}')"
else
  PAYLOAD="$(python3 -c 'import json, sys; print(json.dumps({"chat_id": sys.argv[1], "text": sys.argv[2]}))' \
    "${TELEGRAM_CHAT_ID}" "${MESSAGE}")"
fi

if ! printf 'url = "https://api.telegram.org/bot%s/sendMessage"\n' "${TELEGRAM_BOT_TOKEN}" \
    | curl -fsS -o /dev/null -K - -H "Content-Type: application/json" -d "${PAYLOAD}" 2>/dev/null; then
  echo "ERROR: Failed to send Telegram failure alert for ${UNIT_NAME}." >&2
  exit 1
fi
