#!/bin/bash
set -euo pipefail

if [ -n "${BUILD_WORKSPACE_DIRECTORY:-}" ]; then
  cd "${BUILD_WORKSPACE_DIRECTORY}/infrastructure"
else
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "${SCRIPT_DIR}"
fi

load_env_file() {
  local env_file="$1"
  local line key val first_char last_char
  [ -f "${env_file}" ] || return 0

  while IFS= read -r line || [ -n "${line}" ]; do
    line="${line%$'\r'}"
    case "${line}" in
      ""|\#*)
        continue
        ;;
    esac
    if [[ "${line}" =~ ^[[:space:]]*# ]] || [[ "${line}" =~ ^[[:space:]]*$ ]]; then
      continue
    fi
    line="${line#"${line%%[![:space:]]*}"}"
    if [[ "${line}" == export[[:space:]]* ]]; then
      line="${line#export}"
      line="${line#"${line%%[![:space:]]*}"}"
    fi
    if [[ ! "${line}" =~ ^([A-Za-z_][A-Za-z0-9_]*)=(.*)$ ]]; then
      continue
    fi
    key="${BASH_REMATCH[1]}"
    val="${BASH_REMATCH[2]}"
    val="${val#"${val%%[![:space:]]*}"}"
    val="${val%"${val##*[![:space:]]}"}"
    if [ "${#val}" -ge 2 ]; then
      first_char="${val:0:1}"
      last_char="${val: -1}"
      if { [ "${first_char}" = '"' ] && [ "${last_char}" = '"' ]; } || \
         { [ "${first_char}" = "'" ] && [ "${last_char}" = "'" ]; }; then
        val="${val:1:${#val}-2}"
      fi
    fi
    if [ -z "${!key:-}" ]; then
      export "${key}=${val}"
    fi
  done < "${env_file}"
}

load_env_file ".env"

: "${SCHWAB_API_KEY:?SCHWAB_API_KEY is required (set in environment or infrastructure/.env)}"
: "${SCHWAB_API_SECRET:?SCHWAB_API_SECRET is required (set in environment or infrastructure/.env)}"
: "${TELEGRAM_BOT_TOKEN:?TELEGRAM_BOT_TOKEN is required (set in environment or infrastructure/.env)}"
: "${TELEGRAM_CHAT_ID:?TELEGRAM_CHAT_ID is required (set in environment or infrastructure/.env)}"

export BAO_UID="${BAO_UID:-$(id -u)}"
export BAO_GID="${BAO_GID:-$(id -g)}"

mkdir -p secrets/bao/data secrets/bao/unseal secrets/bao/roles
chmod 0700 secrets secrets/bao secrets/bao/data secrets/bao/unseal secrets/bao/roles

STATIC_KEY_FILE="secrets/bao/unseal/static.key"
if [ ! -s "${STATIC_KEY_FILE}" ]; then
  (
    umask 077
    openssl rand -out "${STATIC_KEY_FILE}.tmp" 32
    mv "${STATIC_KEY_FILE}.tmp" "${STATIC_KEY_FILE}"
  )
fi
chmod 0600 "${STATIC_KEY_FILE}"

docker compose -f docker-compose.yml up -d bao

bao_reachable=0
for _ in $(seq 1 60); do
  if curl -fsS "http://127.0.0.1:8200/v1/sys/health?uninitcode=200&sealedcode=200" >/dev/null 2>&1; then
    bao_reachable=1
    break
  fi
  sleep 1
done
if [ "${bao_reachable}" -ne 1 ]; then
  echo "ERROR: OpenBao did not become reachable on http://127.0.0.1:8200." >&2
  exit 1
fi

INIT_FILE="secrets/bao/init.json"
INITIALIZED="$(curl -fsS "http://127.0.0.1:8200/v1/sys/init" | jq -r '.initialized')"
if [ "${INITIALIZED}" != "true" ]; then
  echo "Initializing persistent OpenBao instance..."
  (
    umask 077
    docker compose -f docker-compose.yml exec -T bao \
      bao operator init -recovery-shares=1 -recovery-threshold=1 -format=json \
      > "${INIT_FILE}.tmp"
    mv "${INIT_FILE}.tmp" "${INIT_FILE}"
  )
  chmod 0600 "${INIT_FILE}"
fi

ROOT_TOKEN="${BAO_ROOT_TOKEN:-}"
if [ -z "${ROOT_TOKEN}" ] && [ -f "${INIT_FILE}" ]; then
  ROOT_TOKEN="$(jq -r '.root_token // empty' "${INIT_FILE}")"
fi
if [ -z "${ROOT_TOKEN}" ]; then
  echo "ERROR: OpenBao root token not found (set BAO_ROOT_TOKEN or ensure ${INIT_FILE} exists)." >&2
  exit 1
fi

bao_unsealed=0
for _ in $(seq 1 60); do
  if curl -fsS "http://127.0.0.1:8200/v1/sys/health" >/dev/null 2>&1; then
    bao_unsealed=1
    break
  fi
  sleep 1
done
if [ "${bao_unsealed}" -ne 1 ]; then
  echo "ERROR: OpenBao did not auto-unseal and report healthy." >&2
  exit 1
fi

bao_exec() {
  docker compose -f docker-compose.yml exec -T -e BAO_TOKEN="${ROOT_TOKEN}" bao bao "$@"
}

SECRETS_LIST="$(bao_exec secrets list -format=json)"
if ! printf '%s' "${SECRETS_LIST}" | jq -e 'has("secret/")' >/dev/null; then
  bao_exec secrets enable -path=secret kv-v2 >/dev/null
fi
if ! printf '%s' "${SECRETS_LIST}" | jq -e 'has("transit/")' >/dev/null; then
  bao_exec secrets enable transit >/dev/null
fi
if ! bao_exec read transit/keys/default >/dev/null 2>&1; then
  if [ -n "${BAO_BACKUP_KEY:-}" ]; then
    jq -n --arg b "${BAO_BACKUP_KEY}" '{backup: $b}' \
      | bao_exec write transit/restore/default - >/dev/null
  else
    bao_exec write -f transit/keys/default >/dev/null
  fi
fi
if ! printf '%s' "${SECRETS_LIST}" | jq -e 'has("pki/")' >/dev/null; then
  bao_exec secrets enable pki >/dev/null
fi
bao_exec secrets tune -max-lease-ttl=87600h pki >/dev/null
if ! curl -fsS "http://127.0.0.1:8200/v1/pki/ca/pem" >/dev/null 2>&1; then
  bao_exec write pki/root/generate/internal common_name="howling.local" ttl=87600h >/dev/null
fi
bao_exec write pki/roles/howling-node-role allow_any_name=true max_ttl="720h" >/dev/null

AUTH_LIST="$(bao_exec auth list -format=json)"
if ! printf '%s' "${AUTH_LIST}" | jq -e 'has("approle/")' >/dev/null; then
  bao_exec auth enable approle >/dev/null
fi

jq -n --arg k "${SCHWAB_API_KEY}" --arg s "${SCHWAB_API_SECRET}" \
  '{api_key: $k, api_secret: $s}' | bao_exec kv put secret/howling/prod/schwab - >/dev/null
jq -n --arg t "${TELEGRAM_BOT_TOKEN}" --arg c "${TELEGRAM_CHAT_ID}" \
  '{token: $t, chat_id: $c}' | bao_exec kv put secret/howling/prod/telegram - >/dev/null
jq -n '{username: "postgres", password: "password"}' \
  | bao_exec kv put secret/howling/prod/database - >/dev/null
jq -n '{username: "postgres", password: "password"}' \
  | bao_exec kv put secret/howling/admin/database - >/dev/null

bao_exec policy write schema_upgrade - >/dev/null <<'EOF'
path "secret/data/howling/admin/database" {
  capabilities = ["read"]
}
EOF

bao_exec policy write auth_service - >/dev/null <<'EOF'
path "secret/data/howling/prod/schwab" {
  capabilities = ["read"]
}
path "secret/data/howling/prod/telegram" {
  capabilities = ["read"]
}
path "secret/data/howling/prod/database" {
  capabilities = ["read"]
}
path "transit/encrypt/default" {
  capabilities = ["update"]
}
path "transit/decrypt/default" {
  capabilities = ["update"]
}
path "pki/issue/howling-node-role" {
  capabilities = ["create", "update"]
}
EOF

bao_exec policy write auth_refresh - >/dev/null <<'EOF'
path "secret/data/howling/prod/schwab" {
  capabilities = ["read"]
}
path "secret/data/howling/prod/telegram" {
  capabilities = ["read"]
}
path "secret/data/howling/prod/database" {
  capabilities = ["read"]
}
path "pki/ca/pem" {
  capabilities = ["read"]
}
path "transit/encrypt/default" {
  capabilities = ["update"]
}
path "transit/decrypt/default" {
  capabilities = ["update"]
}
EOF

bao_exec policy write executor - >/dev/null <<'EOF'
path "secret/data/howling/prod/schwab" {
  capabilities = ["read"]
}
path "secret/data/howling/prod/database" {
  capabilities = ["read"]
}
path "pki/ca/pem" {
  capabilities = ["read"]
}
path "transit/encrypt/default" {
  capabilities = ["update"]
}
path "transit/decrypt/default" {
  capabilities = ["update"]
}
EOF

bao_exec policy write simulation_service - >/dev/null <<'EOF'
path "secret/data/howling/prod/database" {
  capabilities = ["read"]
}
path "transit/encrypt/default" {
  capabilities = ["update"]
}
path "transit/decrypt/default" {
  capabilities = ["update"]
}
path "pki/issue/howling-node-role" {
  capabilities = ["create", "update"]
}
EOF

for svc in schema_upgrade auth_service auth_refresh executor simulation_service; do
  bao_exec write "auth/approle/role/${svc}" \
    token_policies="${svc}" \
    token_ttl="1h" \
    token_max_ttl="24h" \
    secret_id_ttl="0" \
    secret_id_num_uses="0" >/dev/null

  role_dir="secrets/bao/roles/${svc}"
  mkdir -p "${role_dir}"
  chmod 0700 "${role_dir}"
  role_id_file="${role_dir}/role_id"
  secret_id_file="${role_dir}/secret_id"

  needs_creds=0
  if [ ! -s "${role_id_file}" ] || [ ! -s "${secret_id_file}" ]; then
    needs_creds=1
  else
    existing_role_id="$(tr -d '[:space:]' < "${role_id_file}")"
    existing_secret_id="$(tr -d '[:space:]' < "${secret_id_file}")"
    if [ -z "${existing_role_id}" ] || [ -z "${existing_secret_id}" ]; then
      needs_creds=1
    else
      login_payload="$(jq -n --arg r "${existing_role_id}" --arg s "${existing_secret_id}" '{role_id: $r, secret_id: $s}')"
      if ! curl -fsS -X POST "http://127.0.0.1:8200/v1/auth/approle/login" \
          -H "Content-Type: application/json" \
          -d "${login_payload}" >/dev/null 2>&1; then
        needs_creds=1
      fi
    fi
  fi

  if [ "${needs_creds}" -eq 1 ]; then
    (
      umask 077
      bao_exec read -field=role_id "auth/approle/role/${svc}/role-id" > "${role_id_file}.tmp"
      mv "${role_id_file}.tmp" "${role_id_file}"
      bao_exec write -f -field=secret_id "auth/approle/role/${svc}/secret-id" > "${secret_id_file}.tmp"
      mv "${secret_id_file}.tmp" "${secret_id_file}"
    )
    chmod 0600 "${role_id_file}" "${secret_id_file}"
  fi
done

echo "OpenBao bootstrap completed successfully."
