#!/bin/bash
set -euo pipefail

UNIT_NAME="${1:?Usage: send-telegram-alert.sh <unit-name>}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENV_FILE="${SCRIPT_DIR}/../.env"
source "${SCRIPT_DIR}/../env-file.sh"

MESSAGE=""

# Loads Telegram bot credentials from the environment or infrastructure/.env.
load_telegram_credentials() {
  if [ -z "${TELEGRAM_BOT_TOKEN:-}" ]; then
    TELEGRAM_BOT_TOKEN="$(read_env_var "TELEGRAM_BOT_TOKEN" "${ENV_FILE}")"
  fi
  if [ -z "${TELEGRAM_CHAT_ID:-}" ]; then
    TELEGRAM_CHAT_ID="$(read_env_var "TELEGRAM_CHAT_ID" "${ENV_FILE}")"
  fi
  if [ -z "${TELEGRAM_BOT_TOKEN:-}" ] || [ -z "${TELEGRAM_CHAT_ID:-}" ]; then
    echo "ERROR: TELEGRAM_BOT_TOKEN and TELEGRAM_CHAT_ID are required in" \
      "${ENV_FILE}." >&2
    exit 1
  fi
}

# Builds the failure alert body with recent journald logs (max 4096 chars).
build_alert_message() {
  local host_name logs header full_text prefix remaining
  host_name="$(hostname 2>/dev/null || echo "unknown-host")"
  logs="$(journalctl --user -u "${UNIT_NAME}" -n 40 --no-pager 2>&1 || true)"
  header="ALERT: systemd unit ${UNIT_NAME} failed on ${host_name}"

  if [ -n "${logs}" ]; then
    full_text="${header}"$'\n\n'"${logs}"
  else
    full_text="${header}"$'\n\n'"(no journalctl output available)"
  fi

  # Keep the header and tail of logs when the message exceeds 4096 chars.
  if [ "${#full_text}" -gt 4096 ]; then
    prefix="${header}"$'\n\n...\n'
    remaining=$((4096 - ${#prefix}))
    if [ "${remaining}" -gt 0 ]; then
      MESSAGE="${prefix}${logs: -${remaining}}"
    else
      MESSAGE="${full_text:0:4096}"
    fi
  else
    MESSAGE="${full_text}"
  fi
}

# Posts MESSAGE to Telegram while keeping the bot token out of process args.
send_telegram_message() {
  local payload
  if command -v jq >/dev/null 2>&1; then
    payload="$(
      jq -n --arg chat_id "${TELEGRAM_CHAT_ID}" --arg text "${MESSAGE}" \
        '{chat_id: $chat_id, text: $text}'
    )"
  else
    local py_cmd='import json, sys
print(json.dumps({"chat_id": sys.argv[1], "text": sys.argv[2]}))'
    payload="$(
      python3 -c "${py_cmd}" "${TELEGRAM_CHAT_ID}" "${MESSAGE}"
    )"
  fi

  if ! printf 'url = "https://api.telegram.org/bot%s/sendMessage"\n' \
        "${TELEGRAM_BOT_TOKEN}" \
      | curl -fsS -o /dev/null -K - \
        -H "Content-Type: application/json" -d "${payload}" 2>/dev/null; then
    echo "ERROR: Failed to send Telegram failure alert for ${UNIT_NAME}." >&2
    exit 1
  fi
}

main() {
  load_telegram_credentials
  build_alert_message
  send_telegram_message
}

main "$@"
