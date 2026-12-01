#include "services/reader_mcp/handlers/timestamp.h"

#include <chrono>
#include <string>
#include <string_view>

#include "absl/time/civil_time.h"
#include "absl/time/time.h"
#include "services/mcp/tool_handler.h"

namespace howling::reader_mcp {

std::chrono::system_clock::time_point
parse_iso8601_utc(std::string_view value) {
  if (value.empty()) throw mcp::tool_error("Timestamp must not be empty.");
  absl::Time parsed;
  std::string error;
  if (!absl::ParseTime(absl::RFC3339_full, value, &parsed, &error)) {
    throw mcp::tool_error(
        "Invalid ISO-8601 timestamp \"" + std::string(value) + "\": " + error);
  }
  const absl::Time min_supported = absl::FromCivil(
      absl::CivilSecond(1970, 1, 1, 0, 0, 0), absl::UTCTimeZone());
  const absl::Time max_supported = absl::FromCivil(
      absl::CivilSecond(2200, 1, 1, 0, 0, 0), absl::UTCTimeZone());
  if (parsed < min_supported || parsed > max_supported) {
    throw mcp::tool_error(
        "Timestamp \"" + std::string(value) +
        "\" is outside the supported range "
        "[1970-01-01T00:00:00Z, 2200-01-01T00:00:00Z].");
  }
  return absl::ToChronoTime(parsed);
}

std::string
format_utc_timestamp(std::chrono::system_clock::time_point timestamp) {
  const absl::Time absl_time = absl::FromChrono(timestamp);
  return absl::FormatTime(
      "%Y-%m-%dT%H:%M:%E*SZ", absl_time, absl::UTCTimeZone());
}

} // namespace howling::reader_mcp
