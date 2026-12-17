#include "strings/format.h"

#include <chrono>
#include <string>

#include "gtest/gtest.h"

namespace howling {
namespace {

TEST(EscapeMarkdownV2, NoSpecialChars) {
  EXPECT_EQ(escape_markdown_v2("Hello World"), "Hello World");
  EXPECT_EQ(escape_markdown_v2("12345"), "12345");
}

TEST(EscapeMarkdownV2, SpecialChars) {
  // Telegram MarkdownV2 reserved characters:
  // _ * [ ] ( ) ~ ` > # + - = | { } . !
  EXPECT_EQ(escape_markdown_v2("_"), R"(\_)");
  EXPECT_EQ(escape_markdown_v2("*"), R"(\*)");
  EXPECT_EQ(escape_markdown_v2("["), R"(\[)");
  EXPECT_EQ(escape_markdown_v2("]"), R"(\])");
  EXPECT_EQ(escape_markdown_v2("("), R"(\()");
  EXPECT_EQ(escape_markdown_v2(")"), R"(\))");
  EXPECT_EQ(escape_markdown_v2("~"), R"(\~)");
  EXPECT_EQ(escape_markdown_v2("`"), R"(\`)");
  EXPECT_EQ(escape_markdown_v2("."), R"(\.)");
  EXPECT_EQ(escape_markdown_v2("-"), R"(\-)");
}

TEST(EscapeMarkdownV2, FullSet) {
  std::string special = "_*[]()~`>#+-=|{}.!";
  std::string expected = R"(\_\*\[\]\(\)\~\`\>\#\+\-\=\|\{\}\.\!)";
  EXPECT_EQ(escape_markdown_v2(special), expected);
}

TEST(EscapeMarkdownV2, Mixed) {
  std::string input = "Check out: https://den.lupine.farm/callback";
  std::string expected = R"(Check out: https://den\.lupine\.farm/callback)";
  EXPECT_EQ(escape_markdown_v2(input), expected);
}

TEST(ToUpper, ConvertsAsciiLetters) {
  EXPECT_EQ(to_upper(""), "");
  EXPECT_EQ(to_upper("ALREADY_UPPER-123"), "ALREADY_UPPER-123");
  EXPECT_EQ(to_upper("http://LocalHost:8080"), "HTTP://LOCALHOST:8080");
}

TEST(ToLower, ConvertsAsciiLetters) {
  EXPECT_EQ(to_lower(""), "");
  EXPECT_EQ(to_lower("already_lower-123"), "already_lower-123");
  EXPECT_EQ(to_lower("HTTP://LocalHost:8080"), "http://localhost:8080");
}

TEST(ToIso8601, FormatsUtcTimestamps) {
  const std::chrono::sys_days date =
      std::chrono::year{2026} / std::chrono::month{3} / std::chrono::day{15};
  const std::chrono::system_clock::time_point whole_second =
      date + std::chrono::hours{14} + std::chrono::minutes{30};
  const std::chrono::system_clock::time_point fractional =
      whole_second + std::chrono::microseconds{123456};

  EXPECT_EQ(to_iso8601(whole_second), "2026-03-15T14:30:00Z");
  EXPECT_EQ(to_iso8601(fractional), "2026-03-15T14:30:00.123456Z");
  EXPECT_EQ(
      to_iso8601(std::chrono::system_clock::time_point{}),
      "1970-01-01T00:00:00Z");
}

} // namespace
} // namespace howling
