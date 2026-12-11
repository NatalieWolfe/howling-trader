#include "services/reader_mcp/handlers/actions_resource_handler.h"

#include <memory>
#include <vector>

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

class ActionsResourceHandlerTest : public ::testing::Test {
protected:
  ActionsResourceHandlerTest()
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

TEST_F(ActionsResourceHandlerTest, FormatsActions) {
  actions_resource_handler handler(_pool);
  EXPECT_EQ(handler.uri(), "howling://actions");
  EXPECT_EQ(handler.name(), "actions");
  EXPECT_EQ(handler.mime_type(), "application/json");

  const std::vector<action_info> actions = {
      {.id = 1, .name = "HOLD"},
      {.id = 2, .name = "BUY"},
      {.id = 3, .name = "SELL"}};
  EXPECT_CALL(*_mock_db, read_actions_metadata()).WillOnce(Return(actions));

  const Json::Value json = to_json(handler.read());
  ASSERT_EQ(json["actions"].size(), 3U);
  EXPECT_EQ(json["actions"][0]["id"].asInt(), 1);
  EXPECT_EQ(json["actions"][0]["name"].asString(), "HOLD");
  EXPECT_EQ(json["actions"][1]["id"].asInt(), 2);
  EXPECT_EQ(json["actions"][1]["name"].asString(), "BUY");
  EXPECT_EQ(json["actions"][2]["id"].asInt(), 3);
  EXPECT_EQ(json["actions"][2]["name"].asString(), "SELL");
}

} // namespace
} // namespace howling::reader_mcp
