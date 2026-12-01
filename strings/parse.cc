#include "strings/parse.h"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include "absl/time/time.h"

namespace howling {
namespace {

using ::std::chrono::hours;
using ::std::chrono::milliseconds;
using ::std::chrono::minutes;
using ::std::chrono::system_clock;
using ::std::chrono::year;

constexpr std::errc NO_ERROR{};

template <typename T>
bool from_chars(std::string_view str, T& val) {
  return std::from_chars(str.data(), str.data() + str.size(), val).ec ==
      NO_ERROR;
}

} // namespace

system_clock::time_point parse_timepoint(std::string_view timepoint_str) {
  int y, m, d, h, min, s;
  if (std::sscanf(
          std::string{timepoint_str}.c_str(),
          "%d-%d-%d %d:%d:%d",
          &y,
          &m,
          &d,
          &h,
          &min,
          &s) == 6) {
    return std::chrono::sys_days{
               year{y} / static_cast<unsigned>(m) / static_cast<unsigned>(d)} +
        hours{h} + minutes{min} + std::chrono::seconds{s};
  }
  return {};
}

system_clock::time_point parse_iso8601(std::string_view value) {
  if (value.empty()) {
    throw std::invalid_argument("Timestamp must not be empty.");
  }
  absl::Time parsed;
  std::string error;
  if (!absl::ParseTime(absl::RFC3339_full, value, &parsed, &error)) {
    throw std::invalid_argument(
        std::format("Invalid ISO-8601 timestamp \"{}\": {}", value, error));
  }
  static const absl::Time MIN_SUPPORTED = absl::UnixEpoch();
  static const absl::Time MAX_SUPPORTED =
      absl::FromChrono(system_clock::time_point::max());
  if (parsed < MIN_SUPPORTED || parsed > MAX_SUPPORTED) {
    throw std::out_of_range(
        std::format(
            "Timestamp \"{}\" is outside the supported range [{}, {}].",
            value,
            absl::FormatTime(
                "%Y-%m-%dT%H:%M:%E*SZ", MIN_SUPPORTED, absl::UTCTimeZone()),
            absl::FormatTime(
                "%Y-%m-%dT%H:%M:%E*SZ", MAX_SUPPORTED, absl::UTCTimeZone())));
  }
  return absl::ToChronoTime(parsed);
}

milliseconds parse_duration(std::string_view duration_str) {
  milliseconds duration{0};
  int chunk_count = 0;
  int prev_chunk_start = duration_str.size();
  for (int64_t i = static_cast<int64_t>(duration_str.size()) - 1; i >= 0; --i) {
    if (i > 0 && duration_str[i] != ':') continue;

    std::string_view chunk = duration_str.substr(i, prev_chunk_start - i);
    if (chunk[0] == ':') chunk = chunk.substr(1);
    switch (++chunk_count) {
      case 3: { // Hours
        int64_t val;
        if (from_chars(chunk, val)) duration += hours{val};
        break;
      }
      case 2: { // Minutes
        int64_t val;
        if (from_chars(chunk, val)) duration += minutes{val};
        break;
      }
      case 1: { // Seconds
        double val;
        if (from_chars(chunk, val)) {
          duration += milliseconds{static_cast<int64_t>(val * 1000)};
        }
        break;
      }
    }
  }
  return duration;
}

milliseconds parse_gap(std::string_view duration_str) {
  double val;
  if (duration_str.front() == '+') duration_str = duration_str.substr(1);
  if (!from_chars(duration_str, val)) {
    std::cerr << "Failed to parse time gap: " << duration_str << std::endl;
    std::exit(1);
  }
  return milliseconds{static_cast<int64_t>(val * 1000)};
}

int parse_int(std::string_view int_str) {
  int i;
  if (!from_chars(int_str, i)) {
    std::cerr << "Failed to parse integer: \"" << int_str << '"' << std::endl;
    std::exit(1);
  }
  return i;
}

double parse_double(std::string_view double_str) {
  double d;
  if (!from_chars(double_str, d)) {
    std::cerr << "Failed to parse double: \"" << double_str << '"' << std::endl;
    std::exit(1);
  }
  return d;
}

} // namespace howling
