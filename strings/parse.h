#pragma once

#include <chrono>
#include <string_view>

namespace howling {

std::chrono::system_clock::time_point
parse_timepoint(std::string_view timepoint_str);

/**
 * @brief Parses an ISO-8601 / RFC-3339 timestamp with timezone offset to UTC.
 *
 * Accepts `Z`, `+HH:MM`, `-HH:MM`, and optional fractional seconds (for
 * example, `"2026-03-15T14:30:00Z"` or `"2026-03-15T10:30:00.123456-04:00"`),
 * from the Unix epoch (`1970-01-01T00:00:00Z`) through
 * `std::chrono::system_clock::time_point::max()`.
 *
 * @throws std::invalid_argument If @p value is empty, malformed, or lacks a
 *   timezone offset.
 * @throws std::out_of_range If the parsed timestamp is before the Unix epoch
 *   or exceeds `std::chrono::system_clock::time_point::max()`.
 */
[[nodiscard]] std::chrono::system_clock::time_point
parse_iso8601(std::string_view value);

std::chrono::milliseconds parse_duration(std::string_view duration_str);

std::chrono::milliseconds parse_gap(std::string_view duration_str);

int parse_int(std::string_view int_str);

double parse_double(std::string_view double_str);

} // namespace howling
