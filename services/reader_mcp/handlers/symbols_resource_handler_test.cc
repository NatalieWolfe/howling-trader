#include "services/reader_mcp/handlers/symbols_resource_handler.h"

#include <chrono>
#include <memory>

#include "services/db/reader/mock_reader_db.h"
#include "services/db/reader/reader_db.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::reader_mcp {
namespace {

using ::testing::AnyNumber;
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

class SymbolsResourceHandlerTest : public ::testing::Test {
protected:
  SymbolsResourceHandlerTest()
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

TEST_F(SymbolsResourceHandlerTest, FormatsMetadata) {
  symbols_resource_handler handler(_pool);
  EXPECT_EQ(handler.uri(), "howling://symbols");
  EXPECT_EQ(handler.name(), "symbols");
  EXPECT_EQ(handler.mime_type(), "application/json");

  symbols_metadata metadata;
  metadata.symbols.push_back(
      symbol_metadata{
          .symbol_id = 1,
          .symbol_name = "NVDA",
          .min_candle_at = make_utc(2026, 3, 1, 14, 30, 0),
          .max_candle_at = make_utc(2026, 3, 15, 20, 0, 0),
          .trade_count = 42});
  metadata.table_estimates.push_back(
      table_row_estimate{.table_name = "candles", .approx_rows = 123456});

  EXPECT_CALL(*_mock_db, read_symbols_metadata()).WillOnce(Return(metadata));

  const Json::Value json = to_json(handler.read());
  ASSERT_EQ(json["symbols"].size(), 1U);
  EXPECT_EQ(json["symbols"][0]["id"].asInt(), 1);
  EXPECT_EQ(json["symbols"][0]["symbol"].asString(), "NVDA");
  EXPECT_EQ(
      json["symbols"][0]["min_candle_at"].asString(), "2026-03-01T14:30:00Z");
  EXPECT_EQ(
      json["symbols"][0]["max_candle_at"].asString(), "2026-03-15T20:00:00Z");
  EXPECT_TRUE(json["symbols"][0]["min_market_at"].isNull());
  EXPECT_TRUE(json["symbols"][0]["max_market_at"].isNull());
  EXPECT_TRUE(json["symbols"][0]["min_trade_at"].isNull());
  EXPECT_TRUE(json["symbols"][0]["max_trade_at"].isNull());
  EXPECT_EQ(json["symbols"][0]["trade_count"].asInt64(), 42);
  ASSERT_EQ(json["table_estimates"].size(), 1U);
  EXPECT_EQ(json["table_estimates"][0]["table"].asString(), "candles");
  EXPECT_EQ(json["table_estimates"][0]["approx_rows"].asInt64(), 123456);
}

} // namespace
} // namespace howling::reader_mcp
