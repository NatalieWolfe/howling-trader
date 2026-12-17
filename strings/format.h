#pragma once

#include <cctype>
#include <chrono>
#include <string>
#include <string_view>

namespace howling {

inline char to_upper(char c) {
  return std::toupper(c);
}

std::string to_upper(std::string_view text);

std::string to_lower(std::string_view text);

std::string to_string(std::chrono::system_clock::time_point time);

/**
 * @brief Formats a UTC `time_point` as an ISO-8601 UTC string ending in `Z`.
 *
 * For example, `"2026-03-15T14:30:00Z"` (or `"2026-03-15T14:30:00.123456Z"`
 * when sub-second precision is non-zero).
 */
[[nodiscard]] std::string
to_iso8601(std::chrono::system_clock::time_point timestamp);

// Escapes reserved characters for Telegram MarkdownV2 format.
std::string escape_markdown_v2(std::string_view text);

} // namespace howling
