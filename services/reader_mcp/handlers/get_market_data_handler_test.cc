#include "services/reader_mcp/handlers/get_market_data_handler.h"

#include <chrono>
#include <cstdint>
#include <memory>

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

class GetMarketDataHandlerTest : public ::testing::Test {
protected:
  GetMarketDataHandlerTest()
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

TEST_F(GetMarketDataHandlerTest, SchemaSetsStrictMetadata) {
  get_market_data_handler handler(_pool);
  const Json::Value schema = handler.input_schema();
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  ASSERT_EQ(schema["required"].size(), 1U);
  EXPECT_EQ(schema["required"][0].asString(), "symbol");
}

TEST_F(GetMarketDataHandlerTest, HappyPathAndValidation) {
  get_market_data_handler handler(_pool);
  EXPECT_EQ(handler.name(), "get_market_data");
  EXPECT_EQ(handler.annotations().read_only_hint, true);

  const std::chrono::system_clock::time_point tick_time =
      make_utc(2026, 3, 15, 14, 30, 1, 500000);

  market_page page;
  page.has_more = false;
  page.rows.push_back(
      market_row{
          .symbol = stock::AAPL,
          .emitted_at = tick_time,
          .bid = 210.10,
          .bid_lots = 5,
          .ask = 210.20,
          .ask_lots = 8,
          .last = 210.15,
          .last_lots = 2});

  EXPECT_CALL(
      *_mock_db,
      read_market_data(AllOf(
          Field(&market_query::symbol, Eq(stock::AAPL)),
          Field(&market_query::limit, Eq(DEFAULT_LIMIT)),
          Field(&market_query::offset, Eq(0)),
          Field(&market_query::order, Eq(sort_order::DESCENDING)))))
      .WillOnce(Return(page));

  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "AAPL";
  arguments["start_time"] = Json::Value(Json::nullValue);
  arguments["end_time"] = Json::Value(Json::nullValue);

  const mcp::tool_result result = handler.call(arguments);
  EXPECT_TRUE(result.is_ok);

  const Json::Value json = to_json(result.text);
  EXPECT_EQ(json["symbol"].asString(), "AAPL");
  EXPECT_FALSE(json["has_more"].asBool());
  ASSERT_EQ(json["quotes"].size(), 1U);
  EXPECT_EQ(
      json["quotes"][0]["emitted_at"].asString(), "2026-03-15T14:30:01.5Z");
  EXPECT_DOUBLE_EQ(json["quotes"][0]["bid"].asDouble(), 210.10);
  EXPECT_EQ(json["quotes"][0]["ask_lots"].asInt64(), 8);

  // Reject non-object arguments and unknown keys.
  EXPECT_THROW((void)handler.call(Json::Value("AAPL")), mcp::tool_error);
  Json::Value extra_arguments(Json::objectValue);
  extra_arguments["symbol"] = "AAPL";
  extra_arguments["unknown_key"] = true;
  EXPECT_THROW((void)handler.call(extra_arguments), mcp::tool_error);
}

TEST_F(GetMarketDataHandlerTest, SupportsCarryForwardOptionAndValidation) {
  get_market_data_handler handler(_pool);
  const Json::Value schema = handler.input_schema();
  EXPECT_EQ(
      schema["properties"]["carry_forward"]["type"].asString(), "boolean");
  EXPECT_FALSE(schema["properties"]["carry_forward"]["default"].asBool());

  market_page page;
  EXPECT_CALL(
      *_mock_db,
      read_market_data(AllOf(
          Field(&market_query::symbol, Eq(stock::NVDA)),
          Field(&market_query::carry_forward, Eq(true)))))
      .WillOnce(Return(page));

  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "NVDA";
  arguments["carry_forward"] = true;
  const mcp::tool_result result = handler.call(arguments);
  EXPECT_TRUE(result.is_ok);
  const Json::Value body = to_json(result.text);
  EXPECT_TRUE(body["carry_forward"].asBool());

  Json::Value invalid(Json::objectValue);
  invalid["symbol"] = "NVDA";
  invalid["carry_forward"] = "yes";
  EXPECT_THROW((void)handler.call(invalid), mcp::tool_error);
}

} // namespace
} // namespace howling::reader_mcp
