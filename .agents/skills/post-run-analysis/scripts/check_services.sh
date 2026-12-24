#!/usr/bin/env bash
# Strictly read-only service health and deduplicated log-triage report for the
# Howling Trader stack. Only runs `docker ps`, `docker logs`, and `curl`
# against health endpoints. Never mutates containers or reads secrets.
set -euo pipefail

readonly DEFAULT_SINCE="24h"
readonly DEFAULT_MCP_STATUS_URL="http://127.0.0.1:8081/status"
readonly SCHEMA_UPGRADE_CONTAINER="howling-schema_upgrade-1"
readonly TRIAGE_CONTAINERS=(
  "howling-auth_service-1"
  "howling-simulation_service-1"
  "howling-reader_mcp-1"
  "howling-postgres-1"
  "howling-bao-1"
  "howling-grafana"
  "den-gateway"
)

# Tracks existing container names discovered from `docker ps -a`.
declare -A EXISTING_CONTAINERS=()

# Prints CLI usage instructions.
usage() {
  cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Read-only health check and deduplicated log triage for Howling services.

Options:
  --since <duration>        Log window for docker logs
                            (default: ${DEFAULT_SINCE})
  --mcp-status-url <url>    Reader MCP status URL
                            (default: ${DEFAULT_MCP_STATUS_URL})
  -h, --help                Show this help message and exit
EOF
}

# Awk program that filters warning/error/fatal lines, strips timestamps and
# PIDs/thread IDs, and emits tab-separated deduplicated counts.
read -r -d '' TRIAGE_AWK <<'EOF' || true
function trim(text) {
  sub(/^[[:space:]]+/, "", text)
  sub(/[[:space:]]+$/, "", text)
  return text
}

{
  line = $0
  sub(/\r$/, "", line)

  is_abseil = (line ~ /^[WEF][0-9][0-9][0-9][0-9]/)
  lower_line = tolower(line)
  is_keyword = (lower_line ~ /(error|warn|fatal|panic|level=error|level=warn)/)

  if (!is_abseil && !is_keyword) {
    next
  }

  ts = ""
  norm = line

  re_abseil_tid = "^[IWEF][0-9][0-9][0-9][0-9][[:space:]]+" \
      "[0-9][0-9]:[0-9][0-9]:[0-9][0-9](\\.[0-9]+)?[[:space:]]+" \
      "[0-9]+[[:space:]]+"
  re_abseil = "^[IWEF][0-9][0-9][0-9][0-9][[:space:]]+" \
      "[0-9][0-9]:[0-9][0-9]:[0-9][0-9](\\.[0-9]+)?[[:space:]]+"
  re_iso = "^[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9][T ]" \
      "[0-9][0-9]:[0-9][0-9]:[0-9][0-9](\\.[0-9]+)?" \
      "(Z|[+-][0-9][0-9]:?[0-9][0-9]|[[:space:]]+[A-Z][A-Z][A-Z])?[[:space:]]*"
  re_logfmt_t = "t=[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]T" \
      "[0-9][0-9]:[0-9][0-9]:[0-9][0-9](\\.[0-9]+)?" \
      "(Z|[+-][0-9][0-9]:?[0-9][0-9])?"
  re_json_ts = "\"ts\":[[:space:]]*(\"[^\"]+\"|[0-9]+(\\.[0-9]+)?)"

  if (match(line, re_abseil_tid)) {
    prefix = substr(line, 1, RLENGTH)
    sev = substr(line, 1, 1)
    rest = substr(line, RLENGTH + 1)
    ts = prefix
    sub(/^[IWEF]/, "", ts)
    sub(/[[:space:]]+[0-9]+[[:space:]]+$/, "", ts)
    ts = trim(ts)
    norm = sev " " rest
  } else if (match(line, re_abseil)) {
    prefix = substr(line, 1, RLENGTH)
    sev = substr(line, 1, 1)
    rest = substr(line, RLENGTH + 1)
    ts = prefix
    sub(/^[IWEF]/, "", ts)
    ts = trim(ts)
    norm = sev " " rest
  } else if (match(line, re_iso)) {
    ts = trim(substr(line, 1, RLENGTH))
    norm = substr(line, RLENGTH + 1)
    sub(/^\[[0-9]+\][[:space:]]*/, "", norm)
  } else if (match(line, re_logfmt_t)) {
    ts = substr(line, RSTART + 2, RLENGTH - 2)
    norm = substr(line, 1, RSTART - 1) substr(line, RSTART + RLENGTH)
  } else if (match(line, re_json_ts)) {
    ts = substr(line, RSTART, RLENGTH)
    sub(/^"ts":[[:space:]]*/, "", ts)
    gsub(/^"|"$/, "", ts)
    norm = line
    if (!sub(/,"ts":[[:space:]]*("[^"]+"|[0-9]+(\.[0-9]+)?)/, "", norm)) {
      sub(/"ts":[[:space:]]*("[^"]+"|[0-9]+(\.[0-9]+)?),?/, "", norm)
    }
  } else {
    sub(/^\[[0-9]+\][[:space:]]*/, "", norm)
  }

  gsub(/[[:space:]]+/, " ", ts)
  gsub(/[[:space:]]+/, " ", norm)
  norm = trim(norm)
  if (norm == "") {
    norm = trim(line)
    gsub(/[[:space:]]+/, " ", norm)
  }

  counts[norm]++
  if (!(norm in first_ts)) {
    first_ts[norm] = ts
  }
  last_ts[norm] = ts
}

END {
  for (key in counts) {
    printf "%d\t%s\t%s\t%s\n", counts[key], first_ts[key], last_ts[key], key
  }
}
EOF

# Checks whether a container name was seen in `docker ps -a`.
container_exists() {
  local name="$1"
  [[ -n "${EXISTING_CONTAINERS[${name}]+x}" ]]
}

# Section 1: Lists Howling stack containers and records existing names.
check_container_status() {
  echo "=== 1. Container Status ==="
  local ps_output=""
  local ps_rc=0
  local fmt="table {{.Names}}\t{{.Status}}\t{{.CreatedAt}}"
  ps_output="$(docker ps -a --format "${fmt}" 2>&1)" || ps_rc=$?

  if [[ "${ps_rc}" -ne 0 ]]; then
    echo "ERROR: failed to query Docker containers (exit ${ps_rc})."
    echo "${ps_output}"
    echo
    return 0
  fi

  local name=""
  while IFS= read -r name; do
    if [[ -n "${name}" ]]; then
      EXISTING_CONTAINERS["${name}"]=1
    fi
  done < <(printf '%s\n' "${ps_output}" | awk 'NR > 1 { print $1 }')

  local filtered=""
  filtered="$(
    printf '%s\n' "${ps_output}" \
      | awk 'NR == 1 || $1 ~ /^howling-/ || $1 == "den-gateway"'
  )"
  printf '%s\n' "${filtered}"

  local match_count=0
  match_count="$(printf '%s\n' "${filtered}" | awk 'END { print NR - 1 }')"
  if [[ "${match_count}" -le 0 ]]; then
    echo "(no matching containers found)"
  fi
  echo
}

# Section 2: Probes the Reader MCP HTTP status endpoint without aborting.
check_reader_mcp_health() {
  local status_url="$1"
  echo "=== 2. Reader MCP Health ==="
  echo "Endpoint: ${status_url}"

  local curl_output=""
  local curl_rc=0
  curl_output="$(
    curl -sS --connect-timeout 5 --max-time 10 \
      -w "\nHTTP %{http_code}\n" "${status_url}" 2>&1
  )" || curl_rc=$?

  if [[ "${curl_rc}" -ne 0 ]]; then
    echo "Status: UNREACHABLE (curl exit ${curl_rc})"
    if [[ -n "${curl_output}" ]]; then
      printf '%s\n' "${curl_output}"
    fi
    echo
    return 0
  fi

  local http_line=""
  local body=""
  if [[ "${curl_output}" == *$'\n'* ]]; then
    http_line="${curl_output##*$'\n'}"
    body="${curl_output%$'\n'*}"
  else
    http_line="${curl_output}"
    body=""
  fi

  local http_code="unknown"
  if [[ "${http_line}" =~ ^HTTP[[:space:]]+([0-9]{3})$ ]]; then
    http_code="${BASH_REMATCH[1]}"
  else
    body="${curl_output}"
  fi

  if [[ "${http_code}" == "200" ]]; then
    echo "Status: HEALTHY (HTTP 200)"
  elif [[ "${http_code}" == "000" ]]; then
    echo "Status: UNREACHABLE (HTTP 000)"
  else
    echo "Status: UNHEALTHY (HTTP ${http_code})"
  fi

  if [[ -n "${body}" ]]; then
    body="${body%$'\n'}"
    echo "Response:"
    printf '%s\n' "${body}"
  fi
  echo
}

# Section 3: Shows the last 15 lines of schema_upgrade logs if present.
check_schema_upgrade_history() {
  echo "=== 3. Schema Upgrade History ==="
  if ! container_exists "${SCHEMA_UPGRADE_CONTAINER}"; then
    echo "${SCHEMA_UPGRADE_CONTAINER}: container not found (skipped)"
    echo
    return 0
  fi

  local logs_output=""
  local logs_rc=0
  logs_output="$(
    docker logs --tail 15 "${SCHEMA_UPGRADE_CONTAINER}" 2>&1
  )" || logs_rc=$?

  if [[ "${logs_rc}" -ne 0 ]]; then
    echo "ERROR: failed to read ${SCHEMA_UPGRADE_CONTAINER} logs" \
      "(exit ${logs_rc})."
    echo "${logs_output}"
    echo
    return 0
  fi

  if [[ -z "${logs_output}" ]]; then
    echo "(no log output)"
  else
    printf '%s\n' "${logs_output}"
  fi
  echo
}

# Formats deduplicated warning/error rows for a single container's log text.
print_triaged_logs() {
  local logs_text="$1"
  if [[ -z "${logs_text}" ]]; then
    echo "  0 warnings/errors"
    return 0
  fi

  local formatted=""
  formatted="$(
    printf '%s\n' "${logs_text}" \
      | awk "${TRIAGE_AWK}" \
      | LC_ALL=C sort -t$'\t' -k1,1nr -k4,4 \
      | awk -F'\t' '{
          if ($2 == "") {
            printf "  %sx %s\n", $1, $4
          } else if ($1 + 0 == 1) {
            printf "  1x %s [at: %s]\n", $4, $2
          } else {
            printf "  %sx %s [first: %s, last: %s]\n", $1, $4, $2, $3
          }
        }'
  )"

  if [[ -z "${formatted}" ]]; then
    echo "  0 warnings/errors"
    return 0
  fi

  printf '%s\n' "${formatted}"
}

# Section 4: Scans stack containers for deduplicated warnings and errors.
check_log_triage() {
  local since="$1"
  echo "=== 4. Log Triage (since ${since}) ==="

  local container=""
  for container in "${TRIAGE_CONTAINERS[@]}"; do
    echo "[${container}]"
    if ! container_exists "${container}"; then
      echo "  container not found (skipped)"
      continue
    fi

    local logs_output=""
    local logs_rc=0
    logs_output="$(
      docker logs --since "${since}" "${container}" 2>&1
    )" || logs_rc=$?

    if [[ "${logs_rc}" -ne 0 ]]; then
      echo "  ERROR: failed to read logs (exit ${logs_rc})."
      if [[ -n "${logs_output}" ]]; then
        printf '  %s\n' "${logs_output}"
      fi
      continue
    fi

    print_triaged_logs "${logs_output}"
  done
  echo
}

# Section 5: Prints a one-line reminder for ephemeral systemd units.
print_ephemeral_reminder() {
  echo "=== 5. Ephemeral Unit Reminder ==="
  printf '%s %s\n' \
    "Ephemeral profile containers (executor, auth_refresh) are inspected" \
    "via 'journalctl --user -u howling-execute.service' by the operator user."
}

# Parses CLI flags and executes all read-only diagnostic sections.
main() {
  local since="${DEFAULT_SINCE}"
  local mcp_status_url="${DEFAULT_MCP_STATUS_URL}"

  while [[ "$#" -gt 0 ]]; do
    case "$1" in
      --since)
        if [[ "$#" -lt 2 || -z "$2" ]]; then
          echo "ERROR: --since requires a duration argument." >&2
          exit 2
        fi
        since="$2"
        shift 2
        ;;
      --since=*)
        since="${1#--since=}"
        if [[ -z "${since}" ]]; then
          echo "ERROR: --since requires a non-empty duration." >&2
          exit 2
        fi
        shift
        ;;
      --mcp-status-url)
        if [[ "$#" -lt 2 || -z "$2" ]]; then
          echo "ERROR: --mcp-status-url requires a URL argument." >&2
          exit 2
        fi
        mcp_status_url="$2"
        shift 2
        ;;
      --mcp-status-url=*)
        mcp_status_url="${1#--mcp-status-url=}"
        if [[ -z "${mcp_status_url}" ]]; then
          echo "ERROR: --mcp-status-url requires a non-empty URL." >&2
          exit 2
        fi
        shift
        ;;
      -h|--help)
        usage
        exit 0
        ;;
      *)
        echo "ERROR: unknown option '$1'. Run with --help for usage." >&2
        exit 2
        ;;
    esac
  done

  check_container_status
  check_reader_mcp_health "${mcp_status_url}"
  check_schema_upgrade_history
  check_log_triage "${since}"
  print_ephemeral_reminder
}

main "$@"
