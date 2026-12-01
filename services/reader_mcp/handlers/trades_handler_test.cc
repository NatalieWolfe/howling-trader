#include "services/reader_mcp/handlers/trades_handler.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

#include "data/stock.pb.h"
#include "data/trade.pb.h"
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

class TradesHandlerTest : public ::testing::Test {
protected:
  TradesHandlerTest()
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

TEST_F(TradesHandlerTest, SchemaSetsStrictMetadata) {
  trades_handler handler(_pool);
  const Json::Value schema = handler.input_schema();
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_FALSE(schema.isMember("required"));
  ASSERT_EQ(schema["properties"]["action"]["enum"].size(), 3U);
}

TEST_F(TradesHandlerTest, FiltersFallbacksAndValidation) {
  trades_handler handler(_pool);
  EXPECT_EQ(handler.name(), "get_trades");
  EXPECT_EQ(handler.annotations().read_only_hint, true);

  const std::chrono::system_clock::time_point executed_at =
      make_utc(2026, 3, 15, 14, 45, 0);

  trade_page page;
  page.has_more = true;
  page.rows.push_back(
      trade_row{
          .executed_at = executed_at,
          .symbol_id = static_cast<int32_t>(stock::AMD),
          .symbol_name = "",
          .action_id = static_cast<int32_t>(trading::BUY),
          .action_name = "",
          .price = 155.25,
          .quantity = 10,
          .confidence = 0.91,
          .dry_run = false});

  EXPECT_CALL(
      *_mock_db,
      read_trades(AllOf(
          Field(
              &trade_query::symbol_id,
              Eq(std::optional<int32_t>{static_cast<int32_t>(stock::AMD)})),
          Field(
              &trade_query::action_id,
              Eq(std::optional<int32_t>{static_cast<int32_t>(trading::BUY)})),
          Field(&trade_query::dry_run, Eq(std::optional<bool>{false})),
          Field(&trade_query::limit, Eq(25)),
          Field(&trade_query::offset, Eq(5)))))
      .WillOnce(Return(page));

  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "AMD";
  arguments["action"] = "BUY";
  arguments["dry_run"] = false;
  arguments["limit"] = 25;
  arguments["offset"] = 5;

  const mcp::tool_result result = handler.call(arguments);
  EXPECT_FALSE(result.is_error);

  const Json::Value json = to_json(result.text);
  EXPECT_TRUE(json["has_more"].asBool());
  ASSERT_EQ(json["trades"].size(), 1U);
  EXPECT_EQ(json["trades"][0]["symbol"].asString(), "AMD");
  EXPECT_EQ(json["trades"][0]["action"].asString(), "BUY");
  EXPECT_EQ(
      json["trades"][0]["executed_at"].asString(), "2026-03-15T14:45:00Z");
  EXPECT_FALSE(json["trades"][0]["dry_run"].asBool());

  // Reject non-object arguments, unknown keys, non-boolean dry_run, and invalid
  // action enum names.
  EXPECT_THROW((void)handler.call(Json::Value(42)), mcp::tool_error);

  Json::Value bad_action(Json::objectValue);
  bad_action["action"] = "SHORT";
  EXPECT_THROW((void)handler.call(bad_action), mcp::tool_error);

  bad_action["action"] = "ACTION_UNSPECIFIED";
  EXPECT_THROW((void)handler.call(bad_action), mcp::tool_error);

  bad_action["action"] = "buy";
  EXPECT_THROW((void)handler.call(bad_action), mcp::tool_error);

  Json::Value bad_dry_run(Json::objectValue);
  bad_dry_run["dry_run"] = "false";
  EXPECT_THROW((void)handler.call(bad_dry_run), mcp::tool_error);

  Json::Value unknown_key(Json::objectValue);
  unknown_key["dryRun"] = true;
  EXPECT_THROW((void)handler.call(unknown_key), mcp::tool_error);
}

} // namespace
} // namespace howling::reader_mcp
