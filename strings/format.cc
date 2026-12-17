#include "strings/format.h"

#include <cctype>
#include <chrono>
#include <format>
#include <string>
#include <string_view>

#include "absl/time/time.h"

namespace howling {

std::string to_upper(std::string_view text) {
  std::string output;
  output.reserve(text.size());
  for (unsigned char character : text) {
    output.push_back(static_cast<char>(std::toupper(character)));
  }
  return output;
}

std::string to_lower(std::string_view text) {
  std::string output;
  output.reserve(text.size());
  for (unsigned char character : text) {
    output.push_back(static_cast<char>(std::tolower(character)));
  }
  return output;
}

std::string to_string(std::chrono::system_clock::time_point time) {
  return std::format("{:%F %T}", time);
}

std::string to_iso8601(std::chrono::system_clock::time_point timestamp) {
  return absl::FormatTime(
      "%Y-%m-%dT%H:%M:%E*SZ", absl::FromChrono(timestamp), absl::UTCTimeZone());
}

std::string escape_markdown_v2(std::string_view text) {
  std::string escaped;
  escaped.reserve(text.size());
  for (char c : text) {
    switch (c) {
      case '_':
      case '*':
      case '[':
      case ']':
      case '(':
      case ')':
      case '~':
      case '`':
      case '>':
      case '#':
      case '+':
      case '-':
      case '=':
      case '|':
      case '{':
      case '}':
      case '.':
      case '!':
        escaped += '\\';
        escaped += c;
        break;
      default:
        escaped += c;
    }
  }
  return escaped;
}

} // namespace howling
