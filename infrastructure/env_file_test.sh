#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/env-file.sh"

assert_eq() {
  local expected="$1"
  local actual="$2"
  local label="$3"
  if [ "${expected}" != "${actual}" ]; then
    echo "FAIL (${label}): expected '${expected}', got '${actual}'" >&2
    exit 1
  fi
}

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

ENV_FILE="${TMP_DIR}/test.env"
printf '%s\n' \
  '# top comment' \
  '   # indented comment' \
  '' \
  '   ' \
  'PLAIN=hello' \
  'export EXPORTED=world' \
  'DOUBLE_QUOTED="value with spaces"' \
  "SINGLE_QUOTED='literal \$not_expanded'" \
  'MISMATCHED="keep-quotes'\''' \
  'OVERRIDDEN=from_file' \
  'DUPLICATE=first' \
  'DUPLICATE=second' \
  'NOT A VALID LINE' \
  $'CRLF_KEY=crlf_val\r' \
  > "${ENV_FILE}"

# Test read_env_var without mutating the environment.
assert_eq "hello" "$(read_env_var PLAIN "${ENV_FILE}")" "read plain"
assert_eq "world" "$(read_env_var EXPORTED "${ENV_FILE}")" "read export"
assert_eq "value with spaces" \
  "$(read_env_var DOUBLE_QUOTED "${ENV_FILE}")" "read double quotes"
assert_eq 'literal $not_expanded' \
  "$(read_env_var SINGLE_QUOTED "${ENV_FILE}")" "read single quotes"
assert_eq "\"keep-quotes'" \
  "$(read_env_var MISMATCHED "${ENV_FILE}")" "read mismatched quotes"
assert_eq "second" \
  "$(read_env_var DUPLICATE "${ENV_FILE}")" "read last duplicate"
assert_eq "crlf_val" "$(read_env_var CRLF_KEY "${ENV_FILE}")" "read crlf"
assert_eq "" "$(read_env_var MISSING "${ENV_FILE}")" "read missing"
assert_eq "" "${PLAIN:-}" "read_env_var does not export"

# Test load_env_file exports unset keys and preserves caller-provided values.
(
  export OVERRIDDEN="from_caller"
  load_env_file "${ENV_FILE}"
  assert_eq "hello" "${PLAIN}" "load plain"
  assert_eq "world" "${EXPORTED}" "load export"
  assert_eq "value with spaces" "${DOUBLE_QUOTED}" "load double quotes"
  assert_eq 'literal $not_expanded' "${SINGLE_QUOTED}" "load single quotes"
  assert_eq "from_caller" "${OVERRIDDEN}" "preserve caller env"
  assert_eq "crlf_val" "${CRLF_KEY}" "load crlf"
)

# Missing files are tolerated cleanly.
assert_eq "" "$(read_env_var ANY "${TMP_DIR}/missing.env")" "missing file read"
load_env_file "${TMP_DIR}/missing.env"

echo "PASS: env_file_test"
