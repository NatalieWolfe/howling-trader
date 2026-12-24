#include "services/reader_mcp/handlers/get_market_hours_handler.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string>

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

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::Return;
using ::testing::SaveArg;
using ::testing::StrictMock;

std::chrono::system_clock::time_point
make_utc(int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  return date + std::chrono::hours{hour} + std::chrono::minutes{minute} +
      std::chrono::seconds{second};
}

class GetMarketHoursHandlerTest : public ::testing::Test {
protected:
  GetMarketHoursHandlerTest()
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
            reader_db_pool::options{.min_size = 1, .max_size = 1}),
        _handler(_pool) {}

  StrictMock<mock_reader_db>* _mock_db = nullptr;
  reader_db_pool _pool;
  get_market_hours_handler _handler;
};

TEST_F(GetMarketHoursHandlerTest, MetadataAndSchemaAreWellFormed) {
  EXPECT_EQ(_handler.name(), "get_market_hours");
  EXPECT_TRUE(_handler.annotations().read_only_hint);

  const Json::Value schema = _handler.input_schema();
  EXPECT_EQ(schema["type"].asString(), "object");
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_FALSE(schema.isMember("required"));
  EXPECT_EQ(schema["properties"]["start_date"]["format"].asString(), "date");
  EXPECT_EQ(schema["properties"]["end_date"]["format"].asString(), "date");
  EXPECT_EQ(schema["properties"]["limit"]["default"].asInt(), DEFAULT_LIMIT);
  EXPECT_EQ(schema["properties"]["order"]["default"].asString(), "desc");
}

TEST_F(GetMarketHoursHandlerTest, QueriesAndSerializesOpenAndClosedSessions) {
  market_hours_query captured;
  market_hours_page page;
  page.has_more = true;
  page.rows.push_back(
      market_hours_row{
          .market_date = "2026-12-23",
          .market_opened_at = make_utc(2026, 12, 23, 14, 30, 0),
          .market_closed_at = make_utc(2026, 12, 23, 21, 0, 0),
          .pre_market_opened_at = make_utc(2026, 12, 23, 9, 0, 0),
          .after_hours_closed_at = make_utc(2026, 12, 24, 1, 0, 0),
          .updated_at = make_utc(2026, 12, 23, 14, 0, 12)});
  page.rows.push_back(
      market_hours_row{
          .market_date = "2026-12-25",
          .market_opened_at = std::nullopt,
          .market_closed_at = std::nullopt,
          .pre_market_opened_at = std::nullopt,
          .after_hours_closed_at = std::nullopt,
          .updated_at = make_utc(2026, 12, 25, 14, 0, 5)});

  EXPECT_CALL(*_mock_db, read_market_hours(_))
      .WillOnce(::testing::DoAll(SaveArg<0>(&captured), Return(page)));

  Json::Value arguments(Json::objectValue);
  arguments["start_date"] = "2026-12-23";
  arguments["end_date"] = "2026-12-25";
  arguments["order"] = "asc";
  arguments["limit"] = 2;
  arguments["offset"] = 1;

  const mcp::tool_result result = _handler.call(arguments);
  EXPECT_TRUE(result.is_ok);

  EXPECT_EQ(captured.start_date, "2026-12-23");
  EXPECT_EQ(captured.end_date, "2026-12-25");
  EXPECT_EQ(captured.order, sort_order::ASCENDING);
  EXPECT_EQ(captured.limit, 2);
  EXPECT_EQ(captured.offset, 1);

  const Json::Value body = to_json(result.text);
  EXPECT_EQ(body["count"].asInt64(), 2);
  EXPECT_EQ(body["limit"].asInt(), 2);
  EXPECT_EQ(body["offset"].asInt(), 1);
  EXPECT_TRUE(body["has_more"].asBool());

  ASSERT_EQ(body["market_hours"].size(), 2U);
  const Json::Value& open_day = body["market_hours"][0];
  EXPECT_EQ(open_day["market_date"].asString(), "2026-12-23");
  EXPECT_TRUE(open_day["is_open"].asBool());
  EXPECT_EQ(open_day["market_opened_at"].asString(), "2026-12-23T14:30:00Z");
  EXPECT_EQ(open_day["market_closed_at"].asString(), "2026-12-23T21:00:00Z");
  EXPECT_EQ(
      open_day["pre_market_opened_at"].asString(), "2026-12-23T09:00:00Z");
  EXPECT_EQ(
      open_day["after_hours_closed_at"].asString(), "2026-12-24T01:00:00Z");
  EXPECT_EQ(open_day["updated_at"].asString(), "2026-12-23T14:00:12Z");

  const Json::Value& holiday = body["market_hours"][1];
  EXPECT_EQ(holiday["market_date"].asString(), "2026-12-25");
  EXPECT_FALSE(holiday["is_open"].asBool());
  EXPECT_TRUE(holiday["market_opened_at"].isNull());
  EXPECT_TRUE(holiday["market_closed_at"].isNull());
  EXPECT_TRUE(holiday["pre_market_opened_at"].isNull());
  EXPECT_TRUE(holiday["after_hours_closed_at"].isNull());
  EXPECT_EQ(holiday["updated_at"].asString(), "2026-12-25T14:00:05Z");
}

TEST_F(GetMarketHoursHandlerTest, RejectsInvalidDatesAndUnknownArguments) {
  {
    Json::Value arguments(Json::objectValue);
    arguments["start_date"] = "2026-02-30";
    EXPECT_THROW((void)_handler.call(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["start_date"] = "2026-12-25";
    arguments["end_date"] = "2026-12-23";
    EXPECT_THROW((void)_handler.call(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "NVDA";
    EXPECT_THROW((void)_handler.call(arguments), mcp::tool_error);
  }
}

} // namespace
} // namespace howling::reader_mcp
