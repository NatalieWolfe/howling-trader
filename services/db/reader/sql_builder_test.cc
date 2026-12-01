#include "services/db/reader/sql_builder.h"

#include <chrono>
#include <stdexcept>
#include <string>

#include "services/db/pg/types.h"
#include "services/db/reader/reader_db.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::std::chrono::seconds;
using ::std::chrono::system_clock;
using ::testing::HasSubstr;

constexpr system_clock::time_point BASE_TIME{seconds{1'700'000'000}};

TEST(ReaderSqlBuilderTest, ValidatesPaginationBounds) {
  EXPECT_NO_THROW(reader_internal::validate_pagination(1, 0));
  EXPECT_NO_THROW(reader_internal::validate_pagination(100, 50));

  EXPECT_THROW(
      reader_internal::validate_pagination(0, 0), std::invalid_argument);
  EXPECT_THROW(
      reader_internal::validate_pagination(-5, 0), std::invalid_argument);
  EXPECT_THROW(
      reader_internal::validate_pagination(10, -1), std::invalid_argument);
}

TEST(ReaderSqlBuilderTest, AppendsTimeRangeGroupByAndPagination) {
  reader_internal::query_builder builder;
  std::string sql = "SELECT * FROM candles WHERE TRUE";
  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{600};

  reader_internal::append_time_range_and_pagination(
      sql,
      builder,
      "opened_at",
      start_time,
      end_time,
      "GROUP BY opened_at",
      "opened_at",
      sort_order::ASC,
      25,
      10);
  reader_internal::built_query built = builder.finish(std::move(sql));

  EXPECT_THAT(built.sql, HasSubstr("AND opened_at >= $1"));
  EXPECT_THAT(built.sql, HasSubstr("AND opened_at <= $2"));
  EXPECT_THAT(
      built.sql,
      HasSubstr(
          "GROUP BY opened_at ORDER BY opened_at ASC LIMIT $3 OFFSET $4"));

  ASSERT_EQ(built.params.count(), 4);
  EXPECT_EQ(built.params.types()[0], pg::TIMESTAMP_OID);
  EXPECT_EQ(
      pg::decode_timestamp(
          built.params.values()[0],
          built.params.lengths()[0],
          pg::TIMESTAMP_OID),
      start_time);
  EXPECT_EQ(built.params.types()[1], pg::TIMESTAMP_OID);
  EXPECT_EQ(
      pg::decode_timestamp(
          built.params.values()[1],
          built.params.lengths()[1],
          pg::TIMESTAMP_OID),
      end_time);
  EXPECT_EQ(built.params.types()[2], pg::INT8_OID);
  EXPECT_EQ(
      pg::decode_int64(
          built.params.values()[2], built.params.lengths()[2], pg::INT8_OID),
      26);
  EXPECT_EQ(built.params.types()[3], pg::INT8_OID);
  EXPECT_EQ(
      pg::decode_int64(
          built.params.values()[3], built.params.lengths()[3], pg::INT8_OID),
      10);
}

} // namespace
} // namespace howling
