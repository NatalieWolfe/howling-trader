#!/bin/bash
# Shared helpers for safely parsing KEY=VALUE entries from a .env file without
# executing shell expansions.

# Parses a single .env line into _ENV_KEY and _ENV_VAL.
# Returns 0 when the line defines a variable, or 1 if it should be skipped.
_parse_env_line() {
  local line="$1"
  local first_char last_char
  _ENV_KEY=""
  _ENV_VAL=""

  # Strip a trailing CR from CRLF-formatted files.
  line="${line%$'\r'}"
  # Skip blank lines and comment lines (with optional leading whitespace).
  if [[ "${line}" =~ ^[[:space:]]*# ]] || \
     [[ "${line}" =~ ^[[:space:]]*$ ]]; then
    return 1
  fi
  line="${line#"${line%%[![:space:]]*}"}"
  # Strip an optional leading `export` keyword before the assignment.
  if [[ "${line}" == export[[:space:]]* ]]; then
    line="${line#export}"
    line="${line#"${line%%[![:space:]]*}"}"
  fi
  # Skip lines that are not valid `IDENTIFIER=VALUE` assignments.
  if [[ ! "${line}" =~ ^([A-Za-z_][A-Za-z0-9_]*)=(.*)$ ]]; then
    return 1
  fi

  _ENV_KEY="${BASH_REMATCH[1]}"
  _ENV_VAL="${BASH_REMATCH[2]}"
  _ENV_VAL="${_ENV_VAL#"${_ENV_VAL%%[![:space:]]*}"}"
  _ENV_VAL="${_ENV_VAL%"${_ENV_VAL##*[![:space:]]}"}"
  # Unwrap surrounding quotes when the value has at least two characters.
  if [ "${#_ENV_VAL}" -ge 2 ]; then
    first_char="${_ENV_VAL:0:1}"
    last_char="${_ENV_VAL: -1}"
    # Strip quotes only when both ends use the same quote character.
    if { [ "${first_char}" = '"' ] && [ "${last_char}" = '"' ]; } || \
       { [ "${first_char}" = "'" ] && [ "${last_char}" = "'" ]; }; then
      _ENV_VAL="${_ENV_VAL:1:${#_ENV_VAL}-2}"
    fi
  fi
  return 0
}

# Loads KEY=VALUE pairs from $1 into the environment without overwriting
# variables that are already set.
load_env_file() {
  local env_file="$1"
  local line _ENV_KEY _ENV_VAL
  [ -f "${env_file}" ] || return 0

  while IFS= read -r line || [ -n "${line}" ]; do
    # Ignore comments, blank lines, and non-assignment lines.
    if ! _parse_env_line "${line}"; then
      continue
    fi
    # Export only when the caller did not already provide a non-empty value.
    if [ -z "${!_ENV_KEY:-}" ]; then
      export "${_ENV_KEY}=${_ENV_VAL}"
    fi
  done < "${env_file}"
}

# Prints the last assigned value for key $1 in .env file $2 without modifying
# the caller's environment.
read_env_var() {
  local target_key="$1"
  local env_file="$2"
  local line _ENV_KEY _ENV_VAL result=""
  [ -f "${env_file}" ] || return 0

  while IFS= read -r line || [ -n "${line}" ]; do
    # Ignore comments, blank lines, and non-assignment lines.
    if ! _parse_env_line "${line}"; then
      continue
    fi
    # Record the value when this line assigns the requested key.
    if [ "${_ENV_KEY}" = "${target_key}" ]; then
      result="${_ENV_VAL}"
    fi
  done < "${env_file}"

  printf '%s' "${result}"
}
