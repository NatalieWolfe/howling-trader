#!/usr/bin/env bash
# Hermetic unit tests for check_services.sh using mock docker and curl
# binaries on a temporary PATH. Never accesses real Docker or the network.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_SCRIPT="${SCRIPT_DIR}/check_services.sh"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

MOCK_BIN="${TMP_DIR}/bin"
MOCK_STATE="${TMP_DIR}/state"
mkdir -p "${MOCK_BIN}" "${MOCK_STATE}"

# Asserts that actual output contains the expected substring.
assert_contains() {
  local haystack="$1"
  local needle="$2"
  local label="$3"
  if [[ "${haystack}" != *"${needle}"* ]]; then
    echo "FAIL (${label}): expected output to contain '${needle}'" >&2
    echo "--- actual output ---" >&2
    printf '%s\n' "${haystack}" >&2
    echo "---------------------" >&2
    exit 1
  fi
}

# Asserts that actual output does NOT contain the forbidden substring.
assert_not_contains() {
  local haystack="$1"
  local needle="$2"
  local label="$3"
  if [[ "${haystack}" == *"${needle}"* ]]; then
    echo "FAIL (${label}): did not expect output to contain '${needle}'" >&2
    echo "--- actual output ---" >&2
    printf '%s\n' "${haystack}" >&2
    echo "---------------------" >&2
    exit 1
  fi
}

# Asserts that two values are equal.
assert_eq() {
  local expected="$1"
  local actual="$2"
  local label="$3"
  if [[ "${expected}" != "${actual}" ]]; then
    echo "FAIL (${label}): expected '${expected}', got '${actual}'" >&2
    exit 1
  fi
}

# Asserts that first substring appears before second substring in output.
assert_order() {
  local haystack="$1"
  local first="$2"
  local second="$3"
  local label="$4"
  local first_line=""
  local second_line=""
  first_line="$(
    printf '%s\n' "${haystack}" | grep -nF -- "${first}" | head -n 1 \
      | cut -d: -f1
  )"
  second_line="$(
    printf '%s\n' "${haystack}" | grep -nF -- "${second}" | head -n 1 \
      | cut -d: -f1
  )"
  if [[ -z "${first_line}" || -z "${second_line}" ]]; then
    echo "FAIL (${label}): missing expected lines for order check." >&2
    exit 1
  fi
  if [[ "${first_line}" -ge "${second_line}" ]]; then
    echo "FAIL (${label}): expected '${first}' (line ${first_line}) before" \
      "'${second}' (line ${second_line})." >&2
    exit 1
  fi
}

# Installs mock docker and curl binaries that read fixtures from MOCK_STATE.
install_mocks() {
  cat > "${MOCK_BIN}/docker" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

echo "docker $*" >> "${MOCK_STATE}/docker_calls.log"

cmd="${1:-}"
shift || true

case "${cmd}" in
  ps)
    cat "${MOCK_STATE}/docker_ps.txt"
    ;;
  logs)
    container="${!#}"
    if [[ -f "${MOCK_STATE}/fail_logs_${container}" ]]; then
      echo "unexpected docker logs call for ${container}" >&2
      exit 98
    fi
    log_file="${MOCK_STATE}/logs_${container}.txt"
    if [[ -f "${log_file}" ]]; then
      cat "${log_file}"
    fi
    ;;
  *)
    echo "FORBIDDEN non-read-only docker subcommand: ${cmd}" >&2
    exit 99
    ;;
esac
EOF

  cat > "${MOCK_BIN}/curl" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

echo "curl $*" >> "${MOCK_STATE}/curl_calls.log"

rc_file="${MOCK_STATE}/curl_rc.txt"
out_file="${MOCK_STATE}/curl_out.txt"
rc=0
if [[ -f "${rc_file}" ]]; then
  rc="$(cat "${rc_file}")"
fi
if [[ -f "${out_file}" ]]; then
  cat "${out_file}"
fi
exit "${rc}"
EOF

  chmod +x "${MOCK_BIN}/docker" "${MOCK_BIN}/curl"
}

# Resets fixture files in MOCK_STATE between test cases.
reset_state() {
  rm -rf "${MOCK_STATE}"
  mkdir -p "${MOCK_STATE}"
  : > "${MOCK_STATE}/docker_calls.log"
  : > "${MOCK_STATE}/curl_calls.log"
}

# Writes a full healthy `docker ps -a` fixture including an unrelated app.
write_full_ps_fixture() {
  cat > "${MOCK_STATE}/docker_ps.txt" <<'EOF'
NAMES                          STATUS                  CREATED AT
howling-auth_service-1         Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-simulation_service-1   Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-reader_mcp-1           Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-postgres-1             Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-bao-1                  Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-grafana                Up 2 days (healthy)     2026-12-22 00:00:00 UTC
howling-schema_upgrade-1       Exited (0) 2 days ago   2026-12-22 00:00:00 UTC
den-gateway                    Up 2 days               2026-12-22 00:00:00 UTC
unrelated-service              Up 5 days               2026-12-19 00:00:00 UTC
EOF
}

# Writes a healthy curl 200 fixture.
write_healthy_curl_fixture() {
  echo "0" > "${MOCK_STATE}/curl_rc.txt"
  printf '{"status":"ok"}\nHTTP 200\n' > "${MOCK_STATE}/curl_out.txt"
}

# Runs check_services.sh under the mocked PATH.
run_target() {
  env PATH="${MOCK_BIN}:${PATH}" MOCK_STATE="${MOCK_STATE}" \
    "${TARGET_SCRIPT}" "$@"
}

# Test 1: Healthy stack with zero warnings/errors.
test_healthy_stack() {
  reset_state
  write_full_ps_fixture
  write_healthy_curl_fixture

  cat > "${MOCK_STATE}/logs_howling-schema_upgrade-1.txt" <<'EOF'
I1222 00:00:01.000001 1 schema_upgrade.cc:42] Schema already at version 5.
EOF
  cat > "${MOCK_STATE}/logs_howling-auth_service-1.txt" <<'EOF'
I1223 06:00:00.000001 29 server.cc:88] Auth service listening on :50051.
EOF
  cat > "${MOCK_STATE}/logs_howling-postgres-1.txt" <<'EOF'
2026-12-23 06:00:00.000 UTC [1] LOG:  database system is ready
EOF

  local output=""
  output="$(run_target)"

  assert_contains "${output}" "=== 1. Container Status ===" "healthy: sec 1"
  assert_contains "${output}" "howling-auth_service-1" "healthy: auth ps"
  assert_contains "${output}" "den-gateway" "healthy: den-gateway ps"
  assert_not_contains "${output}" "unrelated-service" "healthy: filter ps"
  assert_contains "${output}" "Status: HEALTHY (HTTP 200)" "healthy: mcp"
  assert_contains "${output}" "Schema already at version 5." "healthy: schema"
  assert_contains "${output}" "0 warnings/errors" "healthy: zero warnings"
  assert_not_contains "${output}" "  1x " "healthy: no 1x errors"
  assert_not_contains "${output}" "  2x " "healthy: no 2x errors"
  assert_contains "${output}" \
    "journalctl --user -u howling-execute.service" "healthy: reminder"

  local docker_calls=""
  docker_calls="$(cat "${MOCK_STATE}/docker_calls.log")"
  assert_contains "${docker_calls}" \
    "docker logs --tail 15 howling-schema_upgrade-1" \
    "healthy: schema_upgrade uses --tail 15"
}

# Test 2: Repeated Abseil W warnings collapsed and distinct E error separated.
test_deduplication_and_sorting() {
  reset_state
  write_full_ps_fixture
  write_healthy_curl_fixture

  cat > "${MOCK_STATE}/logs_howling-auth_service-1.txt" <<'EOF'
I1223 06:06:00.000001    29 server.cc:42] Starting poller loop
W1223 06:07:07.912064    29 telegram_poller.cc:349] Poll timed out
W1223 06:08:07.111111    31 telegram_poller.cc:349] Poll timed out
E1223 06:09:15.222222    29 schwab_oauth.cc:112] Token refresh rejected
W1223 06:09:30.333333    29 telegram_poller.cc:349] Poll timed out
W1223 06:10:07.444444    35 telegram_poller.cc:349] Poll timed out
W1223 06:11:07.555555    29 telegram_poller.cc:349] Poll timed out
I1223 06:12:00.000001    29 server.cc:45] Heartbeat ok
EOF

  cat > "${MOCK_STATE}/logs_howling-postgres-1.txt" <<'EOF'
2026-12-23 06:01:00.100 UTC [42] ERROR:  deadlock detected
2026-12-23 06:02:00.200 UTC [77] ERROR:  deadlock detected
2026-12-23 06:03:00.300 UTC [88] ERROR:  deadlock detected
EOF

  cat > "${MOCK_STATE}/logs_howling-bao-1.txt" <<'EOF'
2026-12-23T06:01:00.100Z [WARN]  core: barrier sealed
2026-12-23T06:05:00.200Z [WARN]  core: barrier sealed
EOF

  cat > "${MOCK_STATE}/logs_howling-grafana.txt" <<'EOF'
logger=tsdb.postgres t=2026-12-23T06:01:00Z level=warn msg="Slow query"
logger=tsdb.postgres t=2026-12-23T06:04:00Z level=warn msg="Slow query"
EOF

  cat > "${MOCK_STATE}/logs_den-gateway.txt" <<'EOF'
{"level":"error","ts":1734934027.123,"msg":"upstream dial failed"}
{"level":"error","ts":1734934099.456,"msg":"upstream dial failed"}
EOF

  cat > "${MOCK_STATE}/logs_howling-reader_mcp-1.txt" <<'EOF'
ERROR: plain failure without timestamp
ERROR: plain failure without timestamp
EOF

  local output=""
  output="$(run_target)"

  local expected_w="5x W telegram_poller.cc:349] Poll timed out"
  local first_ts="1223 06:07:07.912064"
  local last_ts="1223 06:11:07.555555"
  local expected_w_ts="[first: ${first_ts}, last: ${last_ts}]"
  local expected_e="1x E schwab_oauth.cc:112] Token refresh rejected"
  local expected_e_ts="[at: 1223 06:09:15.222222]"

  assert_contains "${output}" "${expected_w} ${expected_w_ts}" \
    "dedup: collapsed 5x W"
  assert_contains "${output}" "${expected_e} ${expected_e_ts}" \
    "dedup: distinct 1x E"
  assert_order "${output}" "${expected_w}" "${expected_e}" \
    "dedup: sorted count desc"
  assert_not_contains "${output}" "Starting poller loop" \
    "dedup: info excluded"
  assert_contains "${output}" \
    "3x ERROR: deadlock detected [first: 2026-12-23 06:01:00.100 UTC," \
    "dedup: postgres 3x"
  assert_contains "${output}" \
    "2x [WARN] core: barrier sealed [first: 2026-12-23T06:01:00.100Z," \
    "dedup: bao 2x"
  assert_contains "${output}" \
    '2x logger=tsdb.postgres level=warn msg="Slow query"' \
    "dedup: grafana 2x"
  assert_contains "${output}" \
    '2x {"level":"error","msg":"upstream dial failed"}' \
    "dedup: caddy json 2x"
  assert_contains "${output}" \
    "  2x ERROR: plain failure without timestamp" \
    "dedup: timestampless 2x"
}

# Test 3: Unreachable and non-200 reader_mcp handled without crashing.
test_unhealthy_and_unreachable_mcp() {
  reset_state
  write_full_ps_fixture

  # Case 3a: curl connection refused (exit 7).
  echo "7" > "${MOCK_STATE}/curl_rc.txt"
  echo "curl: (7) Failed to connect to 127.0.0.1 port 8081" \
    > "${MOCK_STATE}/curl_out.txt"

  local output=""
  output="$(run_target)"
  assert_contains "${output}" "Status: UNREACHABLE (curl exit 7)" \
    "mcp down: unreachable"
  assert_contains "${output}" "=== 4. Log Triage (since 24h) ===" \
    "mcp down: triage still runs"
  assert_contains "${output}" "=== 5. Ephemeral Unit Reminder ===" \
    "mcp down: reminder still runs"

  # Case 3b: curl succeeds with HTTP 503.
  echo "0" > "${MOCK_STATE}/curl_rc.txt"
  printf '{"status":"db_disconnected"}\nHTTP 503\n' \
    > "${MOCK_STATE}/curl_out.txt"

  output="$(run_target)"
  assert_contains "${output}" "Status: UNHEALTHY (HTTP 503)" \
    "mcp 503: unhealthy"
  assert_contains "${output}" '{"status":"db_disconnected"}' \
    "mcp 503: body printed"
  assert_contains "${output}" "=== 5. Ephemeral Unit Reminder ===" \
    "mcp 503: completed report"
}

# Test 4: Custom --since and --mcp-status-url forwarded correctly.
test_custom_cli_flags() {
  reset_state
  write_full_ps_fixture
  write_healthy_curl_fixture

  local output=""
  output="$(
    run_target --since 6h --mcp-status-url http://127.0.0.1:9999/status
  )"

  assert_contains "${output}" "=== 4. Log Triage (since 6h) ===" \
    "flags: header shows 6h"
  assert_contains "${output}" "Endpoint: http://127.0.0.1:9999/status" \
    "flags: custom url shown"

  local docker_calls=""
  docker_calls="$(cat "${MOCK_STATE}/docker_calls.log")"
  assert_contains "${docker_calls}" \
    "docker logs --since 6h howling-auth_service-1" \
    "flags: --since forwarded"
  assert_not_contains "${docker_calls}" "--since 24h" \
    "flags: default --since not used"

  local curl_calls=""
  curl_calls="$(cat "${MOCK_STATE}/curl_calls.log")"
  assert_contains "${curl_calls}" "http://127.0.0.1:9999/status" \
    "flags: url forwarded to curl"
}

# Test 5: Missing optional containers (den-gateway, schema_upgrade) skipped.
test_missing_optional_containers() {
  reset_state
  write_healthy_curl_fixture

  cat > "${MOCK_STATE}/docker_ps.txt" <<'EOF'
NAMES                          STATUS                CREATED AT
howling-auth_service-1         Up 1 day (healthy)    2026-12-23 00:00:00 UTC
howling-reader_mcp-1           Up 1 day (healthy)    2026-12-23 00:00:00 UTC
EOF

  # Fail loudly if check_services.sh tries to fetch logs for absent containers.
  touch "${MOCK_STATE}/fail_logs_den-gateway"
  touch "${MOCK_STATE}/fail_logs_howling-schema_upgrade-1"

  local output=""
  output="$(run_target)"

  assert_contains "${output}" \
    "howling-schema_upgrade-1: container not found (skipped)" \
    "missing: schema_upgrade skipped"
  assert_contains "${output}" "[den-gateway]" "missing: den-gateway section"
  assert_contains "${output}" "container not found (skipped)" \
    "missing: optional skipped"
  assert_contains "${output}" "[howling-auth_service-1]" \
    "missing: present container triaged"
}

# Test 6: --help succeeds and unknown flags fail cleanly.
test_help_and_invalid_args() {
  local help_out=""
  help_out="$(run_target --help)"
  assert_contains "${help_out}" "--since <duration>" "help: mentions --since"
  assert_contains "${help_out}" "--mcp-status-url <url>" \
    "help: mentions --mcp-status-url"

  local rc=0
  run_target --unknown-flag >/dev/null 2>&1 || rc=$?
  assert_eq "2" "${rc}" "invalid flag exits 2"
}

install_mocks
test_healthy_stack
test_deduplication_and_sorting
test_unhealthy_and_unreachable_mcp
test_custom_cli_flags
test_missing_optional_containers
test_help_and_invalid_args

echo "PASS: check_services_test"
