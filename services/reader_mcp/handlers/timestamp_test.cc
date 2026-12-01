#include "services/reader_mcp/handlers/timestamp.h"

#include <chrono>

#include "services/mcp/tool_handler.h"
#include "gtest/gtest.h"

namespace howling::reader_mcp {
namespace {

std::chrono::system_clock::time_point make_utc(
    int year,
    int month,
    int day,
    int hour,
    int minute,
    int second,
    int microseconds = 0) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  return date + std::chrono::hours{hour} + std::chrono::minutes{minute} +
      std::chrono::seconds{second} + std::chrono::microseconds{microseconds};
}

TEST(TimestampTest, ParsesAndNormalizesUtcOffsets) {
  const std::chrono::system_clock::time_point expected =
      make_utc(2026, 3, 15, 14, 30, 0);

  EXPECT_EQ(parse_iso8601_utc("2026-03-15T14:30:00Z"), expected);
  EXPECT_EQ(parse_iso8601_utc("2026-03-15T10:30:00-04:00"), expected);
  EXPECT_EQ(parse_iso8601_utc("2026-03-15T16:30:00+02:00"), expected);

  const std::chrono::system_clock::time_point expected_fractional =
      make_utc(2026, 3, 15, 14, 30, 0, 123456);
  EXPECT_EQ(
      parse_iso8601_utc("2026-03-15T10:30:00.123456-04:00"),
      expected_fractional);
  EXPECT_EQ(format_utc_timestamp(expected), "2026-03-15T14:30:00Z");
  EXPECT_EQ(
      format_utc_timestamp(expected_fractional), "2026-03-15T14:30:00.123456Z");
}

TEST(TimestampTest, AcceptsBoundaryTimestamps) {
  EXPECT_EQ(
      parse_iso8601_utc("1970-01-01T00:00:00Z"), make_utc(1970, 1, 1, 0, 0, 0));
  EXPECT_EQ(
      parse_iso8601_utc("2200-01-01T00:00:00Z"), make_utc(2200, 1, 1, 0, 0, 0));
}

TEST(TimestampTest, RejectsInvalidAndOutOfRangeTimestamps) {
  EXPECT_THROW((void)parse_iso8601_utc(""), mcp::tool_error);
  EXPECT_THROW((void)parse_iso8601_utc("not-a-timestamp"), mcp::tool_error);
  EXPECT_THROW((void)parse_iso8601_utc("2026-03-15T14:30:00"), mcp::tool_error);
  EXPECT_THROW(
      (void)parse_iso8601_utc("2026-02-30T00:00:00Z"), mcp::tool_error);
  EXPECT_THROW(
      (void)parse_iso8601_utc("9999-12-31T23:59:59Z"), mcp::tool_error);
  EXPECT_THROW(
      (void)parse_iso8601_utc("2200-01-01T00:00:01Z"), mcp::tool_error);
  EXPECT_THROW(
      (void)parse_iso8601_utc("1969-12-31T23:59:59Z"), mcp::tool_error);
  EXPECT_THROW(
      (void)parse_iso8601_utc("0001-01-01T00:00:00Z"), mcp::tool_error);
}

} // namespace
} // namespace howling::reader_mcp
