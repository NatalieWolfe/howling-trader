#include "services/reader_mcp/handlers/get_candles_handler.h"

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

#include "data/stock.pb.h"
#include "services/db/reader/mock_reader_db.h"
#include "services/db/reader/reader_db.h"
#include "services/mcp/tool_handler.h"
#include "services/reader_mcp/handlers/validation.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::reader_mcp {
namespace {

using ::testing::AllOf;
using ::testing::AnyNumber;
using ::testing::Eq;
using ::testing::Field;
using ::testing::Return;
using ::testing::StrictMock;

std::chrono::system_clock::time_point
make_utc(int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  return date + std::chrono::hours{hour} + std::chrono::minutes{minute} +
      std::chrono::seconds{second};
}

class GetCandlesHandlerTest : public ::testing::Test {
protected:
  GetCandlesHandlerTest()
      : _pool(
            [this]() -> std::unique_ptr<reader_db> {
              auto mock = std::make_unique<StrictMock<mock_reader_db>>();
              EXPECT_CALL(*mock, is_healthy())
                  .Times(AnyNumber())
                  .WillRepeatedly(Return(true));
              EXPECT_CALL(*mock, reset()).Times(AnyNumber());
              _mock_db = mock.get();
              return mock;
            },
            reader_db_pool::options{.min_size = 1, .max_size = 1}) {}

  StrictMock<mock_reader_db>* _mock_db = nullptr;
  reader_db_pool _pool;
};

TEST_F(GetCandlesHandlerTest, SchemaSetsStrictMetadata) {
  get_candles_handler handler(_pool);
  const Json::Value schema = handler.input_schema();
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_EQ(
      schema["properties"]["start_time"]["format"].asString(), "date-time");
  EXPECT_EQ(schema["properties"]["end_time"]["format"].asString(), "date-time");
  EXPECT_EQ(
      schema["properties"]["bucket_seconds"]["maximum"].asInt64(),
      MAX_BUCKET_SECONDS);
  ASSERT_EQ(schema["required"].size(), 1U);
  EXPECT_EQ(schema["required"][0].asString(), "symbol");
}

TEST_F(GetCandlesHandlerTest, HappyPathAndBucket) {
  get_candles_handler handler(_pool);
  EXPECT_EQ(handler.name(), "get_candles");
  EXPECT_EQ(handler.annotations().read_only_hint, true);

  const std::chrono::system_clock::time_point start =
      make_utc(2026, 3, 15, 14, 0, 0);
  const std::chrono::system_clock::time_point end =
      make_utc(2026, 3, 15, 15, 0, 0);

  candle_page page;
  page.has_more = true;
  page.rows.push_back(
      candle_row{
          .symbol = stock::NVDA,
          .opened_at = start,
          .open = 120.5,
          .close = 122.0,
          .high = 123.0,
          .low = 119.5,
          .volume = 50000,
          .duration = std::chrono::seconds{300}});

  EXPECT_CALL(
      *_mock_db,
      read_candles(AllOf(
          Field(&candle_query::symbol, Eq(stock::NVDA)),
          Field(&candle_query::start_time, Eq(std::optional{start})),
          Field(&candle_query::end_time, Eq(std::optional{end})),
          Field(&candle_query::order, Eq(sort_order::ASCENDING)),
          Field(&candle_query::limit, Eq(50)),
          Field(&candle_query::offset, Eq(10)),
          Field(
              &candle_query::bucket_duration,
              Eq(std::optional{std::chrono::seconds{300}})))))
      .WillOnce(Return(page));

  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "NVDA";
  arguments["start_time"] = "2026-03-15T10:00:00-04:00";
  arguments["end_time"] = "2026-03-15T15:00:00Z";
  arguments["limit"] = 50;
  arguments["offset"] = 10;
  arguments["order"] = "asc";
  arguments["bucket_seconds"] = 300;

  const mcp::tool_result result = handler.call(arguments);
  EXPECT_TRUE(result.is_ok);

  const Json::Value json = to_json(result.text);
  EXPECT_EQ(json["symbol"].asString(), "NVDA");
  EXPECT_EQ(json["bucket_seconds"].asInt64(), 300);
  EXPECT_EQ(json["count"].asInt64(), 1);
  EXPECT_EQ(json["limit"].asInt(), 50);
  EXPECT_EQ(json["offset"].asInt(), 10);
  EXPECT_TRUE(json["has_more"].asBool());
  ASSERT_EQ(json["candles"].size(), 1U);
  EXPECT_EQ(json["candles"][0]["opened_at"].asString(), "2026-03-15T14:00:00Z");
  EXPECT_DOUBLE_EQ(json["candles"][0]["open"].asDouble(), 120.5);
  EXPECT_EQ(json["candles"][0]["volume"].asInt64(), 50000);
}

TEST_F(GetCandlesHandlerTest, RejectsInvalidInputs) {
  get_candles_handler handler(_pool);

  // Reject non-object tool arguments.
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::arrayValue)), mcp::tool_error);

  // Reject missing required symbol argument.
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::objectValue)), mcp::tool_error);

  // Reject unknown argument keys so mistyped filters are never ignored.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    arguments["bucket"] = 60;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Reject unknown or non-canonical symbol names.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "DOGE";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["symbol"] = "SYMBOL_UNSPECIFIED";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["symbol"] = "nvda";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Reject non-positive or excessively large bucket_seconds values.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    arguments["bucket_seconds"] = 0;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["bucket_seconds"] = -60;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["bucket_seconds"] = Json::Int64{MAX_BUCKET_SECONDS + 1};
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["bucket_seconds"] = Json::Value{
        static_cast<Json::UInt64>(std::numeric_limits<int64_t>::max()) + 1};
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Reject out-of-range or non-integer limit and offset values.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    arguments["limit"] = 0;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["limit"] = MAX_LIMIT + 1;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["limit"] = true;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["limit"] = 10.5;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["limit"] = 10;
    arguments["offset"] = -1;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["offset"] = Json::Int64{
        static_cast<int64_t>(std::numeric_limits<int32_t>::max()) + 1};
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Reject unrecognized sort order values.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    arguments["order"] = "sideways";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Reject inverted time ranges where start_time exceeds end_time.
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    arguments["start_time"] = "2026-03-15T15:00:00Z";
    arguments["end_time"] = "2026-03-15T14:00:00Z";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }
}

} // namespace
} // namespace howling::reader_mcp
