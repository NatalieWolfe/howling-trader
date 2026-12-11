#include "services/reader_mcp/handlers/schema_resource_handler.h"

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

class SchemaResourceHandlerTest : public ::testing::Test {
protected:
  SchemaResourceHandlerTest()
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

TEST_F(SchemaResourceHandlerTest, FormatsSchema) {
  schema_resource_handler handler(_pool);
  EXPECT_EQ(handler.uri(), "howling://schema");
  EXPECT_EQ(handler.name(), "schema");
  EXPECT_EQ(handler.mime_type(), "application/json");

  schema_metadata metadata;
  metadata.schema_version = 4;
  metadata.tables.push_back(
      table_metadata{
          .table_name = "candles",
          .columns = {
              {.column_name = "symbol",
               .data_type = "integer",
               .is_nullable = false},
              {.column_name = "open",
               .data_type = "double precision",
               .is_nullable = false}}});

  EXPECT_CALL(*_mock_db, read_schema_metadata()).WillOnce(Return(metadata));

  const Json::Value json = to_json(handler.read());
  EXPECT_EQ(json["schema_version"].asInt(), 4);
  ASSERT_EQ(json["tables"].size(), 1U);
  EXPECT_EQ(json["tables"][0]["name"].asString(), "candles");
  ASSERT_EQ(json["tables"][0]["columns"].size(), 2U);
  EXPECT_EQ(json["tables"][0]["columns"][0]["name"].asString(), "symbol");
  EXPECT_EQ(json["tables"][0]["columns"][0]["data_type"].asString(), "integer");
  EXPECT_FALSE(json["tables"][0]["columns"][0]["is_nullable"].asBool());
  EXPECT_EQ(json["tables"][0]["columns"][1]["name"].asString(), "open");
}

} // namespace
} // namespace howling::reader_mcp
