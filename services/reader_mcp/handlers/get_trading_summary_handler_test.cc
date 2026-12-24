#include "services/reader_mcp/handlers/get_trading_summary_handler.h"

#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "data/stock.pb.h"
#include "services/db/reader/mock_reader_db.h"
#include "services/db/reader/reader_db.h"
#include "services/mcp/tool_handler.h"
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

class GetTradingSummaryHandlerTest : public ::testing::Test {
protected:
  GetTradingSummaryHandlerTest()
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

TEST_F(GetTradingSummaryHandlerTest, SchemaSetsStrictMetadata) {
  get_trading_summary_handler handler(_pool);
  const Json::Value schema = handler.input_schema();
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_FALSE(schema.isMember("required"));
}

TEST_F(GetTradingSummaryHandlerTest, RejectsEmptyClockCallback) {
  EXPECT_THROW(
      (void)get_trading_summary_handler(_pool, nullptr), std::invalid_argument);
}

TEST_F(
    GetTradingSummaryHandlerTest,
    DefaultsToLast24HoursAndIncludesZeroTradeSymbols) {
  const std::chrono::system_clock::time_point fixed_now =
      make_utc(2026, 3, 15, 20, 0, 0);
  const std::chrono::system_clock::time_point expected_start =
      fixed_now - std::chrono::hours(24);

  get_trading_summary_handler handler(
      _pool, [fixed_now]() { return fixed_now; });
  EXPECT_EQ(handler.name(), "get_trading_summary");
  EXPECT_EQ(handler.annotations().read_only_hint, true);

  std::vector<trading_summary_row> rows;
  rows.push_back(
      trading_summary_row{
          .symbol = stock::NVDA,
          .total_trades = 2,
          .buy_count = 1,
          .sell_count = 1,
          .hold_count = 0,
          .buy_quantity = 10,
          .sell_quantity = 10,
          .buy_notional = 1200.0,
          .sell_notional = 1250.0,
          .dry_run_count = 0,
          .live_count = 2,
          .avg_confidence = 0.85,
          .first_trade_at = make_utc(2026, 3, 15, 14, 0, 0),
          .last_trade_at = make_utc(2026, 3, 15, 16, 0, 0),
          .candle_count = 390,
          .open = 119.0,
          .close = 125.0,
          .high = 126.0,
          .low = 118.5,
          .total_volume = 1000000,
          .rth_candle_count = 385,
          .rth_missing_minutes = 5,
          .rth_open = 120.0,
          .rth_close = 124.5});
  // Include a symbol with candles and zero trades to verify null trade fields.
  rows.push_back(
      trading_summary_row{
          .symbol = stock::MU,
          .total_trades = 0,
          .candle_count = 390,
          .open = 95.0,
          .close = 96.5,
          .high = 97.0,
          .low = 94.5,
          .total_volume = 250000});

  EXPECT_CALL(
      *_mock_db,
      read_trading_summary(AllOf(
          Field(&summary_query::symbol, Eq(std::nullopt)),
          Field(&summary_query::dry_run, Eq(std::nullopt)),
          Field(&summary_query::start_time, Eq(std::optional{expected_start})),
          Field(&summary_query::end_time, Eq(std::optional{fixed_now})))))
      .WillOnce(Return(rows));

  const mcp::tool_result result = handler.call(Json::Value(Json::objectValue));
  EXPECT_TRUE(result.is_ok);

  const Json::Value json = to_json(result.text);
  EXPECT_EQ(json["start_time"].asString(), "2026-03-14T20:00:00Z");
  EXPECT_EQ(json["end_time"].asString(), "2026-03-15T20:00:00Z");
  ASSERT_EQ(json["summaries"].size(), 2U);

  EXPECT_EQ(json["summaries"][0]["symbol"].asString(), "NVDA");
  EXPECT_DOUBLE_EQ(json["summaries"][0]["buy_notional"].asDouble(), 1200.0);
  EXPECT_DOUBLE_EQ(json["summaries"][0]["sell_notional"].asDouble(), 1250.0);
  EXPECT_EQ(json["summaries"][0]["rth_candle_count"].asInt64(), 385);
  EXPECT_EQ(json["summaries"][0]["rth_missing_minutes"].asInt64(), 5);
  EXPECT_DOUBLE_EQ(json["summaries"][0]["rth_open"].asDouble(), 120.0);
  EXPECT_DOUBLE_EQ(json["summaries"][0]["rth_close"].asDouble(), 124.5);

  EXPECT_EQ(json["summaries"][1]["symbol"].asString(), "MU");
  EXPECT_EQ(json["summaries"][1]["total_trades"].asInt64(), 0);
  EXPECT_TRUE(json["summaries"][1]["avg_confidence"].isNull());
  EXPECT_TRUE(json["summaries"][1]["first_trade_at"].isNull());
  EXPECT_EQ(json["summaries"][1]["candle_count"].asInt64(), 390);
  EXPECT_TRUE(json["summaries"][1]["rth_candle_count"].isNull());
  EXPECT_TRUE(json["summaries"][1]["rth_missing_minutes"].isNull());
  EXPECT_TRUE(json["summaries"][1]["rth_open"].isNull());
  EXPECT_TRUE(json["summaries"][1]["rth_close"].isNull());
}

TEST_F(GetTradingSummaryHandlerTest, SingleBoundsFiltersAndInvalidInputs) {
  get_trading_summary_handler handler(_pool);
  const std::chrono::system_clock::time_point start =
      make_utc(2026, 3, 15, 13, 30, 0);
  const std::chrono::system_clock::time_point end =
      make_utc(2026, 3, 15, 20, 0, 0);

  EXPECT_CALL(
      *_mock_db,
      read_trading_summary(AllOf(
          Field(&summary_query::symbol, Eq(std::nullopt)),
          Field(&summary_query::dry_run, Eq(std::nullopt)),
          Field(&summary_query::start_time, Eq(std::optional{start})),
          Field(&summary_query::end_time, Eq(std::nullopt)))))
      .WillOnce(Return(std::vector<trading_summary_row>{}));

  Json::Value start_only_arguments(Json::objectValue);
  start_only_arguments["start_time"] = "2026-03-15T13:30:00Z";
  const mcp::tool_result start_result = handler.call(start_only_arguments);
  EXPECT_TRUE(start_result.is_ok);
  const Json::Value start_json = to_json(start_result.text);
  EXPECT_EQ(start_json["start_time"].asString(), "2026-03-15T13:30:00Z");
  EXPECT_TRUE(start_json["end_time"].isNull());

  EXPECT_CALL(
      *_mock_db,
      read_trading_summary(AllOf(
          Field(&summary_query::symbol, Eq(std::optional{stock::NVDA})),
          Field(&summary_query::dry_run, Eq(std::optional<bool>{true})),
          Field(&summary_query::start_time, Eq(std::nullopt)),
          Field(&summary_query::end_time, Eq(std::optional{end})))))
      .WillOnce(Return(std::vector<trading_summary_row>{}));

  Json::Value end_only_arguments(Json::objectValue);
  end_only_arguments["symbol"] = "NVDA";
  end_only_arguments["dry_run"] = true;
  end_only_arguments["end_time"] = "2026-03-15T20:00:00Z";
  const mcp::tool_result end_result = handler.call(end_only_arguments);
  EXPECT_TRUE(end_result.is_ok);
  const Json::Value end_json = to_json(end_result.text);
  EXPECT_TRUE(end_json["start_time"].isNull());
  EXPECT_EQ(end_json["end_time"].asString(), "2026-03-15T20:00:00Z");

  // Reject inverted ranges, non-object arguments, non-boolean dry_run, and
  // unknown keys.
  Json::Value bad_range(Json::objectValue);
  bad_range["start_time"] = "2026-03-15T16:00:00Z";
  bad_range["end_time"] = "2026-03-15T15:00:00Z";
  EXPECT_THROW((void)handler.call(bad_range), mcp::tool_error);

  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::nullValue)), mcp::tool_error);

  Json::Value bad_dry_run(Json::objectValue);
  bad_dry_run["dry_run"] = 1;
  EXPECT_THROW((void)handler.call(bad_dry_run), mcp::tool_error);

  Json::Value unknown_key(Json::objectValue);
  unknown_key["start"] = "2026-03-15T13:30:00Z";
  EXPECT_THROW((void)handler.call(unknown_key), mcp::tool_error);
}

} // namespace
} // namespace howling::reader_mcp
