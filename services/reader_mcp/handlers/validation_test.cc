#include "services/reader_mcp/handlers/validation.h"

#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "services/db/reader/reader_db.h"
#include "services/mcp/tool_handler.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::reader_mcp {
namespace {

std::chrono::system_clock::time_point
make_utc(int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  return date + std::chrono::hours{hour} + std::chrono::minutes{minute} +
      std::chrono::seconds{second};
}

TEST(ValidationTest, ValidateAllowedArgumentsRejectsNonObjectsAndUnknownKeys) {
  Json::Value valid(Json::objectValue);
  valid["symbol"] = "NVDA";
  EXPECT_NO_THROW(validate_allowed_arguments(valid, {"symbol", "limit"}));

  EXPECT_THROW(
      validate_allowed_arguments(Json::Value(Json::arrayValue), {"symbol"}),
      mcp::tool_error);
  EXPECT_THROW(
      validate_allowed_arguments(Json::Value(Json::nullValue), {"symbol"}),
      mcp::tool_error);

  Json::Value unknown(Json::objectValue);
  unknown["symbol"] = "NVDA";
  unknown["unexpected"] = true;
  EXPECT_THROW(
      validate_allowed_arguments(unknown, {"symbol"}), mcp::tool_error);
}

TEST(ValidationTest, EnumParsingAndNameFallback) {
  EXPECT_EQ(parse_symbol("NVDA"), stock::NVDA);
  EXPECT_THROW((void)parse_symbol("SYMBOL_UNSPECIFIED"), mcp::tool_error);
  EXPECT_THROW((void)parse_symbol("nvda"), mcp::tool_error);
  EXPECT_EQ(format_symbol_name(stock::NVDA), "NVDA");
  EXPECT_EQ(format_symbol_name(stock::SYMBOL_UNSPECIFIED), "UNKNOWN");
  EXPECT_EQ(format_symbol_name(static_cast<stock::Symbol>(999999)), "UNKNOWN");

  EXPECT_EQ(parse_action("BUY"), trading::BUY);
  EXPECT_THROW((void)parse_action("ACTION_UNSPECIFIED"), mcp::tool_error);
  EXPECT_THROW((void)parse_action("buy"), mcp::tool_error);
  EXPECT_EQ(format_action_name(trading::SELL), "SELL");
  EXPECT_EQ(format_action_name(trading::ACTION_UNSPECIFIED), "UNKNOWN");
  EXPECT_EQ(
      format_action_name(static_cast<trading::Action>(999999)), "UNKNOWN");
}

TEST(ValidationTest, RejectsLargeUnsignedIntegersAndInvalidNumericTypes) {
  const Json::Value too_large_uint64{
      static_cast<Json::UInt64>(std::numeric_limits<int64_t>::max()) + 1};

  {
    Json::Value arguments(Json::objectValue);
    arguments["bucket_seconds"] = too_large_uint64;
    EXPECT_THROW(
        (void)get_optional_positive_int64(arguments, "bucket_seconds"),
        mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["limit"] = too_large_uint64;
    EXPECT_THROW((void)get_pagination(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["offset"] = too_large_uint64;
    EXPECT_THROW((void)get_pagination(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["limit"] = 10.5;
    EXPECT_THROW((void)get_pagination(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["limit"] = true;
    EXPECT_THROW((void)get_pagination(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["offset"] = Json::Int64{
        static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1};
    EXPECT_THROW((void)get_pagination(arguments), mcp::tool_error);
  }
}

TEST(ValidationTest, OptionalFieldsTreatJsonNullAsUnset) {
  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = Json::Value(Json::nullValue);
  arguments["dry_run"] = Json::Value(Json::nullValue);
  arguments["bucket_seconds"] = Json::Value(Json::nullValue);
  arguments["start_time"] = Json::Value(Json::nullValue);
  arguments["end_time"] = Json::Value(Json::nullValue);
  arguments["limit"] = Json::Value(Json::nullValue);
  arguments["offset"] = Json::Value(Json::nullValue);
  arguments["order"] = Json::Value(Json::nullValue);

  EXPECT_EQ(get_optional_string(arguments, "symbol"), std::nullopt);
  EXPECT_EQ(get_optional_bool(arguments, "dry_run"), std::nullopt);
  EXPECT_EQ(
      get_optional_positive_int64(arguments, "bucket_seconds"), std::nullopt);
  const auto [start_time, end_time] = parse_time_range(arguments);
  EXPECT_EQ(start_time, std::nullopt);
  EXPECT_EQ(end_time, std::nullopt);
  const auto [limit, offset] = get_pagination(arguments);
  EXPECT_EQ(limit, DEFAULT_LIMIT);
  EXPECT_EQ(offset, 0);
  EXPECT_EQ(parse_sort_order(arguments), sort_order::DESCENDING);
}

TEST(ValidationTest, ParseTimeRangeAndJsonNullableHelpers) {
  Json::Value valid_range(Json::objectValue);
  valid_range["start_time"] = "2026-03-15T14:00:00Z";
  valid_range["end_time"] = "2026-03-15T15:00:00Z";
  const auto [start_time, end_time] = parse_time_range(valid_range);
  EXPECT_EQ(start_time, make_utc(2026, 3, 15, 14, 0, 0));
  EXPECT_EQ(end_time, make_utc(2026, 3, 15, 15, 0, 0));

  Json::Value inverted_range(Json::objectValue);
  inverted_range["start_time"] = "2026-03-15T16:00:00Z";
  inverted_range["end_time"] = "2026-03-15T15:00:00Z";
  EXPECT_THROW((void)parse_time_range(inverted_range), mcp::tool_error);

  EXPECT_TRUE(to_json_timestamp_or_null(std::nullopt).isNull());
  EXPECT_EQ(
      to_json_timestamp_or_null(make_utc(2026, 3, 15, 14, 0, 0)).asString(),
      "2026-03-15T14:00:00Z");
  EXPECT_TRUE(to_json_double_or_null(std::nullopt).isNull());
  EXPECT_DOUBLE_EQ(to_json_double_or_null(42.5).asDouble(), 42.5);
}

TEST(ValidationTest, SchemaHelpersBuildStrictMetadata) {
  Json::Value properties(Json::objectValue);
  add_symbol_schema(properties, "Symbol description.");
  add_dry_run_schema(properties);
  add_time_range_schema(properties, "Start suffix.", "End suffix.");
  add_pagination_schema(properties);

  const Json::Value schema =
      make_tool_input_schema(std::move(properties), {"symbol"});
  EXPECT_EQ(schema["type"].asString(), "object");
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  ASSERT_EQ(schema["required"].size(), 1U);
  EXPECT_EQ(schema["required"][0].asString(), "symbol");
  EXPECT_EQ(
      schema["properties"]["start_time"]["format"].asString(), "date-time");
  EXPECT_EQ(schema["properties"]["end_time"]["format"].asString(), "date-time");
  EXPECT_EQ(schema["properties"]["limit"]["maximum"].asInt(), MAX_LIMIT);
  EXPECT_EQ(schema["properties"]["limit"]["default"].asInt(), DEFAULT_LIMIT);
  EXPECT_EQ(schema["properties"]["order"]["default"].asString(), "desc");
}

TEST(ValidationTest, ParseDateRangeValidatesFormatCalendarAndOrder) {
  Json::Value valid(Json::objectValue);
  valid["start_date"] = "2026-12-23";
  valid["end_date"] = "2026-12-24";
  const auto [start_date, end_date] = parse_date_range(valid);
  EXPECT_EQ(start_date, "2026-12-23");
  EXPECT_EQ(end_date, "2026-12-24");

  Json::Value unset(Json::objectValue);
  unset["start_date"] = Json::Value(Json::nullValue);
  unset["end_date"] = Json::Value(Json::nullValue);
  const auto [null_start, null_end] = parse_date_range(unset);
  EXPECT_EQ(null_start, std::nullopt);
  EXPECT_EQ(null_end, std::nullopt);

  for (const char* bad :
       {"2026-1-01", "2026/01/01", "2026-02-29", "2026-13-01", "not-a-date"}) {
    Json::Value invalid(Json::objectValue);
    invalid["start_date"] = bad;
    EXPECT_THROW((void)parse_date_range(invalid), mcp::tool_error);
  }

  Json::Value inverted(Json::objectValue);
  inverted["start_date"] = "2026-12-25";
  inverted["end_date"] = "2026-12-24";
  EXPECT_THROW((void)parse_date_range(inverted), mcp::tool_error);

  Json::Value properties(Json::objectValue);
  add_date_range_schema(properties);
  EXPECT_EQ(properties["start_date"]["format"].asString(), "date");
  EXPECT_EQ(properties["end_date"]["format"].asString(), "date");
}

} // namespace
} // namespace howling::reader_mcp
