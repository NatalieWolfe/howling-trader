#include "strings/parse.h"

#include <chrono>
#include <stdexcept>

#include "gtest/gtest.h"

namespace howling {
namespace {

using std::chrono_literals::operator""min;
using std::chrono_literals::operator""ms;
using std::chrono_literals::operator""h;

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

// MARK: parse_iso8601

TEST(ParseIso8601, ParsesAndNormalizesOffsets) {
  const std::chrono::system_clock::time_point expected =
      make_utc(2026, 3, 15, 14, 30, 0);

  EXPECT_EQ(parse_iso8601("2026-03-15T14:30:00Z"), expected);
  EXPECT_EQ(parse_iso8601("2026-03-15T10:30:00-04:00"), expected);
  EXPECT_EQ(parse_iso8601("2026-03-15T16:30:00+02:00"), expected);

  const std::chrono::system_clock::time_point expected_fractional =
      make_utc(2026, 3, 15, 14, 30, 0, 123456);
  EXPECT_EQ(
      parse_iso8601("2026-03-15T10:30:00.123456-04:00"), expected_fractional);
}

TEST(ParseIso8601, AcceptsBoundaryTimestamps) {
  EXPECT_EQ(
      parse_iso8601("1970-01-01T00:00:00Z"), make_utc(1970, 1, 1, 0, 0, 0));
  EXPECT_EQ(
      parse_iso8601("2262-04-11T23:47:16.854775807Z"),
      std::chrono::system_clock::time_point::max());
}

TEST(ParseIso8601, RejectsInvalidAndOutOfRangeTimestamps) {
  EXPECT_THROW((void)parse_iso8601(""), std::invalid_argument);
  EXPECT_THROW((void)parse_iso8601("not-a-timestamp"), std::invalid_argument);
  EXPECT_THROW(
      (void)parse_iso8601("2026-03-15T14:30:00"), std::invalid_argument);
  EXPECT_THROW(
      (void)parse_iso8601("2026-02-30T00:00:00Z"), std::invalid_argument);

  EXPECT_THROW((void)parse_iso8601("9999-12-31T23:59:59Z"), std::out_of_range);
  EXPECT_THROW(
      (void)parse_iso8601("2262-04-11T23:47:16.854775808Z"), std::out_of_range);
  EXPECT_THROW((void)parse_iso8601("1969-12-31T23:59:59Z"), std::out_of_range);
  EXPECT_THROW((void)parse_iso8601("0001-01-01T00:00:00Z"), std::out_of_range);
}

// MARK: parse_duration

TEST(ParseDuration, ParsesMilliseconds) {
  EXPECT_EQ(parse_duration("123"), 123000ms);
  EXPECT_EQ(parse_duration("123.456"), 123456ms);
  EXPECT_EQ(parse_duration("123.456789"), 123456ms);

  EXPECT_EQ(parse_duration(":123.456"), 123456ms);
  EXPECT_EQ(parse_duration("::123.456"), 123456ms);
}

TEST(ParseDuration, ParsesMinutes) {
  EXPECT_EQ(parse_duration("1:23"), 1min + 23000ms);
  EXPECT_EQ(parse_duration("12:3"), 12min + 3000ms);
  EXPECT_EQ(parse_duration("12:03"), 12min + 3000ms);
  EXPECT_EQ(parse_duration("1:55.018"), 1min + 55018ms);

  EXPECT_EQ(parse_duration("1:"), 1min);
  EXPECT_EQ(parse_duration(":1:23"), 1min + 23000ms);
}

TEST(ParseDuration, ParsesHours) {
  EXPECT_EQ(parse_duration("1:2:3"), 1h + 2min + 3000ms);
  EXPECT_EQ(parse_duration("12:34:56.789"), 12h + 34min + 56789ms);

  EXPECT_EQ(parse_duration("1:2:"), 1h + 2min);
  EXPECT_EQ(parse_duration("1::"), 1h);
  EXPECT_EQ(parse_duration("1::3"), 1h + 3000ms);
}

// MARK: parse_gap

TEST(ParseGap, ParsesInteger) {
  EXPECT_EQ(parse_gap("1"), 1000ms);
}
TEST(ParseGap, ParsesFloat) {
  EXPECT_EQ(parse_gap("1.234"), 1234ms);
}
TEST(ParseGap, ParsesPlusPrefix) {
  EXPECT_EQ(parse_gap("+1.234"), 1234ms);
}

// MARK: parse_int

TEST(ParseInt, ParsesInteger) {
  EXPECT_EQ(parse_int("1"), 1);
}

// MARK: parse_double

TEST(ParseDouble, ParsesFloatingPointNumber) {
  EXPECT_EQ(parse_double("1.234"), 1.234);
}

} // namespace
} // namespace howling
