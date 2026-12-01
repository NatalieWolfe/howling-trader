#pragma once

#include <chrono>
#include <string>
#include <string_view>

namespace howling::reader_mcp {

/**
 * @brief Parses an ISO-8601 / RFC-3339 timestamp with timezone offset to UTC.
 *
 * Accepts `Z`, `+HH:MM`, `-HH:MM`, and optional fractional seconds within the
 * supported range `[1970-01-01T00:00:00Z, 2200-01-01T00:00:00Z]`. Throws
 * `howling::mcp::tool_error` if the timestamp is invalid, lacks a timezone, or
 * is out of range.
 */
[[nodiscard]] std::chrono::system_clock::time_point
parse_iso8601_utc(std::string_view value);

/**
 * @brief Formats a UTC time_point as an ISO-8601 UTC string ending in `Z`.
 */
[[nodiscard]] std::string
format_utc_timestamp(std::chrono::system_clock::time_point timestamp);

} // namespace howling::reader_mcp
