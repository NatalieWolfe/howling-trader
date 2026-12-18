#!/bin/bash
set -euo pipefail

# Change to the infrastructure directory so relative paths match compose.
if [ -n "${BUILD_WORKSPACE_DIRECTORY:-}" ]; then
  cd "${BUILD_WORKSPACE_DIRECTORY}/infrastructure"
else
  SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
  cd "${SCRIPT_DIR}"
fi

# Load shared .env helpers and populate unset secrets from infrastructure/.env.
source "./env-file.sh"
load_env_file ".env"

# Verify required credentials are available before bootstrapping OpenBao.
ENV_HINT="set in environment or infrastructure/.env"
: "${SCHWAB_API_KEY:?SCHWAB_API_KEY is required (${ENV_HINT})}"
: "${SCHWAB_API_SECRET:?SCHWAB_API_SECRET is required (${ENV_HINT})}"
: "${TELEGRAM_BOT_TOKEN:?TELEGRAM_BOT_TOKEN is required (${ENV_HINT})}"
: "${TELEGRAM_CHAT_ID:?TELEGRAM_CHAT_ID is required (${ENV_HINT})}"

# Run OpenBao as the host user so bind-mounted data and keys stay writable.
export BAO_UID="${BAO_UID:-$(id -u)}"
export BAO_GID="${BAO_GID:-$(id -g)}"

ROOT_TOKEN="${BAO_ROOT_TOKEN:-}"

# Runs a bao CLI command inside the OpenBao container using the root token.
bao_exec() {
  docker compose -f docker-compose.yml exec -T \
    -e BAO_TOKEN="${ROOT_TOKEN}" bao bao "$@"
}

# Creates restricted OpenBao directories and generates the static unseal key.
prepare_directories_and_unseal_key() {
  mkdir -p secrets/bao/data secrets/bao/unseal secrets/bao/roles
  chmod 0700 \
    secrets secrets/bao secrets/bao/data secrets/bao/unseal secrets/bao/roles

  local static_key_file="secrets/bao/unseal/static.key"
  # OpenBao static seal requires an exact 32-byte AES-256-GCM key.
  if [ ! -s "${static_key_file}" ]; then
    (
      umask 077
      openssl rand -out "${static_key_file}.tmp" 32
      mv "${static_key_file}.tmp" "${static_key_file}"
    )
  fi
  chmod 0600 "${static_key_file}"
}

# Starts OpenBao and waits up to 60s for its HTTP API to accept requests.
start_and_wait_for_bao() {
  docker compose -f docker-compose.yml up -d bao

  local health_url="http://127.0.0.1:8200/v1/sys/health"
  local bao_reachable=0
  for _ in $(seq 1 60); do
    if curl -fsS "${health_url}?uninitcode=200&sealedcode=200" \
        >/dev/null 2>&1; then
      bao_reachable=1
      break
    fi
    sleep 1
  done
  if [ "${bao_reachable}" -ne 1 ]; then
    echo "ERROR: OpenBao did not become reachable on http://127.0.0.1:8200." \
      >&2
    exit 1
  fi
}

# Initializes persistent OpenBao on first run, loads ROOT_TOKEN, and waits
# until auto-unseal completes.
initialize_and_unseal_bao() {
  local init_file="secrets/bao/init.json"
  local initialized
  initialized="$(
    curl -fsS "http://127.0.0.1:8200/v1/sys/init" | jq -r '.initialized'
  )"
  # Initialize OpenBao and save recovery/root credentials if uninitialized.
  if [ "${initialized}" != "true" ]; then
    echo "Initializing persistent OpenBao instance..."
    (
      umask 077
      docker compose -f docker-compose.yml exec -T bao \
        bao operator init \
        -recovery-shares=1 -recovery-threshold=1 -format=json \
        > "${init_file}.tmp"
      mv "${init_file}.tmp" "${init_file}"
    )
    chmod 0600 "${init_file}"
  fi

  # Fall back to the saved root token from init.json if BAO_ROOT_TOKEN is unset.
  if [ -z "${ROOT_TOKEN}" ] && [ -f "${init_file}" ]; then
    ROOT_TOKEN="$(jq -r '.root_token // empty' "${init_file}")"
  fi
  if [ -z "${ROOT_TOKEN}" ]; then
    echo "ERROR: OpenBao root token not found (set BAO_ROOT_TOKEN or ensure" \
      "${init_file} exists)." >&2
    exit 1
  fi

  # Wait up to 60s for OpenBao to auto-unseal and report healthy.
  local bao_unsealed=0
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
}

# Enables KV v2, Transit, PKI, and AppRole auth idempotently.
configure_secret_engines() {
  local secrets_list auth_list
  secrets_list="$(bao_exec secrets list -format=json)"

  # Enable KV v2 at secret/ for application credentials.
  if ! printf '%s' "${secrets_list}" | jq -e 'has("secret/")' >/dev/null; then
    bao_exec secrets enable -path=secret kv-v2 >/dev/null
  fi
  # Enable Transit for encrypting database tokens.
  if ! printf '%s' "${secrets_list}" | jq -e 'has("transit/")' >/dev/null; then
    bao_exec secrets enable transit >/dev/null
  fi
  # Create or restore the default transit encryption key if missing.
  if ! bao_exec read transit/keys/default >/dev/null 2>&1; then
    if [ -n "${BAO_BACKUP_KEY:-}" ]; then
      jq -n --arg b "${BAO_BACKUP_KEY}" '{backup: $b}' \
        | bao_exec write transit/restore/default - >/dev/null
    else
      bao_exec write -f transit/keys/default >/dev/null
    fi
  fi
  # Enable PKI and configure the internal CA and service certificate role.
  if ! printf '%s' "${secrets_list}" | jq -e 'has("pki/")' >/dev/null; then
    bao_exec secrets enable pki >/dev/null
  fi
  bao_exec secrets tune -max-lease-ttl=87600h pki >/dev/null
  # Generate the internal root CA if none exists yet (unconfigured returns 204).
  local ca_pem
  ca_pem="$(
    curl -fsS "http://127.0.0.1:8200/v1/pki/ca/pem" 2>/dev/null || true
  )"
  if [[ "${ca_pem}" != *"BEGIN CERTIFICATE"* ]]; then
    bao_exec write pki/root/generate/internal \
      common_name="howling.local" ttl=87600h >/dev/null
  fi
  bao_exec write pki/roles/howling-node-role \
    allow_any_name=true max_ttl="720h" >/dev/null

  # Enable AppRole authentication for per-service non-root login.
  auth_list="$(bao_exec auth list -format=json)"
  if ! printf '%s' "${auth_list}" | jq -e 'has("approle/")' >/dev/null; then
    bao_exec auth enable approle >/dev/null
  fi
}

# Writes Schwab, Telegram, and Postgres credentials into OpenBao KV v2.
seed_kv_secrets() {
  jq -n --arg k "${SCHWAB_API_KEY}" --arg s "${SCHWAB_API_SECRET}" \
    '{api_key: $k, api_secret: $s}' \
    | bao_exec kv put secret/howling/prod/schwab - >/dev/null
  jq -n --arg t "${TELEGRAM_BOT_TOKEN}" --arg c "${TELEGRAM_CHAT_ID}" \
    '{token: $t, chat_id: $c}' \
    | bao_exec kv put secret/howling/prod/telegram - >/dev/null
  jq -n '{username: "postgres", password: "password"}' \
    | bao_exec kv put secret/howling/prod/database - >/dev/null
  jq -n '{username: "postgres", password: "password"}' \
    | bao_exec kv put secret/howling/admin/database - >/dev/null
}

# Installs least-privilege HCL policies for each application service.
write_service_policies() {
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
}

# Creates AppRole roles and writes verified role_id/secret_id files.
provision_approle_credentials() {
  local svc role_dir role_id_file secret_id_file needs_creds
  local existing_role_id existing_secret_id login_payload
  local services=(
    schema_upgrade
    auth_service
    auth_refresh
    executor
    simulation_service
  )

  for svc in "${services[@]}"; do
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

    # Re-issue credentials if files are missing, empty, or rejected by OpenBao.
    needs_creds=0
    if [ ! -s "${role_id_file}" ] || [ ! -s "${secret_id_file}" ]; then
      needs_creds=1
    else
      existing_role_id="$(tr -d '[:space:]' < "${role_id_file}")"
      existing_secret_id="$(tr -d '[:space:]' < "${secret_id_file}")"
      if [ -z "${existing_role_id}" ] || [ -z "${existing_secret_id}" ]; then
        needs_creds=1
      else
        login_payload="$(
          jq -n --arg r "${existing_role_id}" --arg s "${existing_secret_id}" \
            '{role_id: $r, secret_id: $s}'
        )"
        if ! curl -fsS -X POST "http://127.0.0.1:8200/v1/auth/approle/login" \
            -H "Content-Type: application/json" \
            -d "${login_payload}" >/dev/null 2>&1; then
          needs_creds=1
        fi
      fi
    fi

    # Atomically write fresh role_id and secret_id with owner-only permissions.
    if [ "${needs_creds}" -eq 1 ]; then
      (
        umask 077
        bao_exec read -field=role_id "auth/approle/role/${svc}/role-id" \
          > "${role_id_file}.tmp"
        mv "${role_id_file}.tmp" "${role_id_file}"
        bao_exec write -f -field=secret_id \
          "auth/approle/role/${svc}/secret-id" > "${secret_id_file}.tmp"
        mv "${secret_id_file}.tmp" "${secret_id_file}"
      )
      chmod 0600 "${role_id_file}" "${secret_id_file}"
    fi
  done
}

main() {
  prepare_directories_and_unseal_key
  start_and_wait_for_bao
  initialize_and_unseal_bao
  configure_secret_engines
  seed_kv_secrets
  write_service_policies
  provision_approle_credentials
  echo "OpenBao bootstrap completed successfully."
}

main "$@"
