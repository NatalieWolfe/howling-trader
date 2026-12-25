#include "services/db/reader/sql_builder.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "services/db/pg/types.h"
#include "services/db/reader/reader_db.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::std::chrono::seconds;
using ::std::chrono::system_clock;
using ::testing::HasSubstr;
using ::testing::Not;

constexpr system_clock::time_point BASE_TIME{seconds{1'700'000'000}};

std::string_view bound_view(const pg::param_binder& params, int index) {
  return std::string_view{
      params.values()[index],
      static_cast<std::size_t>(params.lengths()[index])};
}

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

TEST(ReaderSqlBuilderTest, BindsPositionalParametersForWholeQuery) {
  reader_internal::query_builder builder{R"sql(
    SELECT * FROM candles WHERE symbol = $1 AND opened_at >= $2
    UNION ALL
    SELECT * FROM candles WHERE symbol = $1 AND opened_at <= $2
  )sql"};
  builder.bind(int32_t{7}).bind(BASE_TIME);

  reader_internal::built_query built = builder.finish();
  EXPECT_THAT(built.sql, HasSubstr("WHERE symbol = $1 AND opened_at >= $2"));
  EXPECT_THAT(built.sql, HasSubstr("WHERE symbol = $1 AND opened_at <= $2"));
  ASSERT_EQ(built.params.count(), 2);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 0), built.params.types()[0]),
      7);
  EXPECT_EQ(
      built.params.types()[1], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 1), built.params.types()[1]),
      BASE_TIME);
}

TEST(ReaderSqlBuilderTest, AppendsTimeRangeVariants) {
  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{600};

  // Both bounds use BETWEEN.
  {
    reader_internal::query_builder builder{"SELECT * FROM candles WHERE TRUE"};
    builder.append_time_range("opened_at", start_time, end_time);
    reader_internal::built_query built = builder.finish();
    EXPECT_THAT(built.sql, HasSubstr("AND opened_at BETWEEN $1 AND $2"));
    ASSERT_EQ(built.params.count(), 2);
  }

  // Start bound only uses >=.
  {
    reader_internal::query_builder builder{"SELECT * FROM candles WHERE TRUE"};
    builder.append_time_range("opened_at", start_time, std::nullopt);
    reader_internal::built_query built = builder.finish();
    EXPECT_THAT(built.sql, HasSubstr("AND opened_at >= $1"));
    ASSERT_EQ(built.params.count(), 1);
  }

  // End bound only uses <=.
  {
    reader_internal::query_builder builder{"SELECT * FROM candles WHERE TRUE"};
    builder.append_time_range("opened_at", std::nullopt, end_time);
    reader_internal::built_query built = builder.finish();
    EXPECT_THAT(built.sql, HasSubstr("AND opened_at <= $1"));
    ASSERT_EQ(built.params.count(), 1);
  }
}

TEST(ReaderSqlBuilderTest, AppendsTimeRangeGroupOrderAndPagination) {
  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{600};

  reader_internal::query_builder builder{"SELECT * FROM candles WHERE TRUE"};
  builder.append_time_range("opened_at", start_time, end_time)
      .append_group_by("opened_at")
      .append_order_by("opened_at", sort_order::ASCENDING)
      .append_pagination(25, 10);
  reader_internal::built_query built = builder.finish();

  EXPECT_THAT(built.sql, HasSubstr("AND opened_at BETWEEN $1 AND $2"));
  EXPECT_THAT(
      built.sql,
      HasSubstr(
          "GROUP BY opened_at ORDER BY opened_at ASC LIMIT $3 OFFSET $4"));

  ASSERT_EQ(built.params.count(), 4);
  EXPECT_EQ(
      built.params.types()[0], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 0), built.params.types()[0]),
      start_time);
  EXPECT_EQ(
      built.params.types()[1], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 1), built.params.types()[1]),
      end_time);
  EXPECT_EQ(built.params.types()[2], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 2), built.params.types()[2]),
      26);
  EXPECT_EQ(built.params.types()[3], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 3), built.params.types()[3]),
      10);
}

TEST(ReaderSqlBuilderTest, RejectsEmptyGroupByAndOrderByColumns) {
  reader_internal::query_builder builder{"SELECT 1"};
  EXPECT_THROW((void)builder.append_group_by(""), std::invalid_argument);
  EXPECT_THROW(
      (void)builder.append_order_by("", sort_order::DESCENDING),
      std::invalid_argument);
}

TEST(ReaderSqlBuilderTest, ValidatesCandlesPaginationAndBucketDuration) {
  candle_query bad_limit{.symbol = stock::NVDA, .limit = 0};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(bad_limit),
      std::invalid_argument);

  candle_query bad_offset{.symbol = stock::NVDA, .limit = 10, .offset = -1};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(bad_offset),
      std::invalid_argument);

  candle_query zero_bucket{
      .symbol = stock::NVDA,
      .limit = 10,
      .offset = 0,
      .bucket_duration = seconds{0}};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(zero_bucket),
      std::invalid_argument);

  candle_query negative_bucket{
      .symbol = stock::NVDA,
      .limit = 10,
      .offset = 0,
      .bucket_duration = seconds{-60}};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(negative_bucket),
      std::invalid_argument);

  candle_query overflow_bucket{
      .symbol = stock::NVDA,
      .limit = 10,
      .offset = 0,
      .bucket_duration =
          seconds{std::numeric_limits<int64_t>::max() / 1'000'000 + 1}};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(overflow_bucket),
      std::invalid_argument);

  candle_query max_int64_bucket{
      .symbol = stock::NVDA,
      .limit = 10,
      .offset = 0,
      .bucket_duration = seconds{std::numeric_limits<int64_t>::max()}};
  EXPECT_THROW(
      (void)reader_internal::build_candles_sql(max_int64_bucket),
      std::invalid_argument);
}

TEST(ReaderSqlBuilderTest, BuildsRawCandlesSqlAndParams) {
  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{3600};
  candle_query query{
      .symbol = stock::AAPL,
      .start_time = start_time,
      .end_time = end_time,
      .order = sort_order::ASCENDING,
      .limit = 50,
      .offset = 10};
  reader_internal::built_query built =
      reader_internal::build_candles_sql(query);
  EXPECT_THAT(built.sql, HasSubstr("WHERE symbol = $1"));
  EXPECT_THAT(built.sql, HasSubstr("AND opened_at BETWEEN $2 AND $3"));
  EXPECT_THAT(
      built.sql, HasSubstr("ORDER BY opened_at ASC LIMIT $4 OFFSET $5"));

  ASSERT_EQ(built.params.count(), 5);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 0), built.params.types()[0]),
      static_cast<int32_t>(stock::AAPL));
  EXPECT_EQ(
      built.params.types()[1], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 1), built.params.types()[1]),
      start_time);
  EXPECT_EQ(
      built.params.types()[2], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 2), built.params.types()[2]),
      end_time);
  EXPECT_EQ(built.params.types()[3], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 3), built.params.types()[3]),
      51);
  EXPECT_EQ(built.params.types()[4], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 4), built.params.types()[4]),
      10);
}

TEST(ReaderSqlBuilderTest, BuildsBucketedCandlesSqlAndParams) {
  candle_query query{
      .symbol = stock::AAPL,
      .order = sort_order::DESCENDING,
      .limit = 20,
      .offset = 0,
      .bucket_duration = seconds{300}};
  reader_internal::built_query built =
      reader_internal::build_candles_sql(query);
  EXPECT_THAT(built.sql, HasSubstr("date_bin("));
  EXPECT_THAT(built.sql, HasSubstr("secs => $1::DOUBLE PRECISION"));
  EXPECT_THAT(built.sql, HasSubstr("ARRAY_AGG(open ORDER BY opened_at ASC)"));
  EXPECT_THAT(built.sql, HasSubstr("ARRAY_AGG(close ORDER BY opened_at DESC)"));
  EXPECT_THAT(built.sql, HasSubstr("COALESCE(SUM(volume), 0)::BIGINT"));
  EXPECT_THAT(built.sql, HasSubstr("WHERE symbol = $2"));
  EXPECT_THAT(
      built.sql,
      HasSubstr(
          "GROUP BY symbol, bin_opened_at ORDER BY bin_opened_at DESC "
          "LIMIT $3 OFFSET $4"));

  ASSERT_EQ(built.params.count(), 4);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 0), built.params.types()[0]),
      300);
  EXPECT_EQ(built.params.types()[1], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 1), built.params.types()[1]),
      static_cast<int32_t>(stock::AAPL));
  EXPECT_EQ(built.params.types()[2], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 2), built.params.types()[2]),
      21);
  EXPECT_EQ(built.params.types()[3], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 3), built.params.types()[3]),
      0);
}

TEST(ReaderSqlBuilderTest, BuildsMarketDataSqlAndParams) {
  market_query bad_market{.symbol = stock::NVDA, .limit = -5};
  EXPECT_THROW(
      (void)reader_internal::build_market_data_sql(bad_market),
      std::invalid_argument);

  system_clock::time_point start_time = BASE_TIME + seconds{60};
  market_query query{
      .symbol = stock::NVDA,
      .start_time = start_time,
      .order = sort_order::DESCENDING,
      .limit = 100,
      .offset = 5};
  reader_internal::built_query built =
      reader_internal::build_market_data_sql(query);
  EXPECT_THAT(built.sql, HasSubstr("FROM market"));
  EXPECT_THAT(built.sql, HasSubstr("WHERE symbol = $1"));
  EXPECT_THAT(built.sql, HasSubstr("AND emitted_at >= $2"));
  EXPECT_THAT(
      built.sql, HasSubstr("ORDER BY emitted_at DESC LIMIT $3 OFFSET $4"));

  ASSERT_EQ(built.params.count(), 4);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 0), built.params.types()[0]),
      static_cast<int32_t>(stock::NVDA));
  EXPECT_EQ(
      built.params.types()[1], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 1), built.params.types()[1]),
      start_time);
  EXPECT_EQ(built.params.types()[2], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 2), built.params.types()[2]),
      101);
  EXPECT_EQ(built.params.types()[3], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 3), built.params.types()[3]),
      5);
}

TEST(ReaderSqlBuilderTest, BuildsIndexFriendlyTradesSqlAndParams) {
  trade_query bad_trade{.limit = 10, .offset = -2};
  EXPECT_THROW(
      (void)reader_internal::build_trades_sql(bad_trade),
      std::invalid_argument);

  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{120};
  trade_query query{
      .symbol = stock::NVDA,
      .action = trading::BUY,
      .dry_run = false,
      .start_time = start_time,
      .end_time = end_time,
      .order = sort_order::DESCENDING,
      .limit = 25,
      .offset = 3};
  reader_internal::built_query built = reader_internal::build_trades_sql(query);
  EXPECT_THAT(built.sql, HasSubstr("FROM trades"));
  EXPECT_THAT(built.sql, Not(HasSubstr("v_trades")));
  EXPECT_THAT(built.sql, HasSubstr("AND symbol = $1"));
  EXPECT_THAT(built.sql, HasSubstr("AND action = $2"));
  EXPECT_THAT(built.sql, HasSubstr("AND dry_run = $3"));
  EXPECT_THAT(built.sql, HasSubstr("AND executed_at BETWEEN $4 AND $5"));
  EXPECT_THAT(
      built.sql, HasSubstr("ORDER BY executed_at DESC LIMIT $6 OFFSET $7"));

  ASSERT_EQ(built.params.count(), 7);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 0), built.params.types()[0]),
      static_cast<int32_t>(stock::NVDA));
  EXPECT_EQ(built.params.types()[1], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 1), built.params.types()[1]),
      static_cast<int32_t>(trading::BUY));
  EXPECT_EQ(built.params.types()[2], pg::type_id_for<bool>());
  EXPECT_FALSE(
      pg::decode_bool(bound_view(built.params, 2), built.params.types()[2]));
  EXPECT_EQ(
      built.params.types()[3], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 3), built.params.types()[3]),
      start_time);
  EXPECT_EQ(
      built.params.types()[4], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 4), built.params.types()[4]),
      end_time);
  EXPECT_EQ(built.params.types()[5], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 5), built.params.types()[5]),
      26);
  EXPECT_EQ(built.params.types()[6], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 6), built.params.types()[6]),
      3);
}

TEST(ReaderSqlBuilderTest, BuildsTradesSqlWithNoFilters) {
  trade_query query{.order = sort_order::ASCENDING, .limit = 15, .offset = 0};
  reader_internal::built_query built = reader_internal::build_trades_sql(query);
  EXPECT_THAT(built.sql, Not(HasSubstr("AND symbol")));
  EXPECT_THAT(built.sql, Not(HasSubstr("AND action")));
  EXPECT_THAT(built.sql, Not(HasSubstr("AND dry_run")));
  EXPECT_THAT(built.sql, Not(HasSubstr("AND executed_at")));
  EXPECT_THAT(
      built.sql, HasSubstr("ORDER BY executed_at ASC LIMIT $1 OFFSET $2"));

  ASSERT_EQ(built.params.count(), 2);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 0), built.params.types()[0]),
      16);
  EXPECT_EQ(built.params.types()[1], pg::type_id_for<int64_t>());
  EXPECT_EQ(
      pg::decode_int64(bound_view(built.params, 1), built.params.types()[1]),
      0);
}

TEST(ReaderSqlBuilderTest, BuildsTradingSummaryWithOuterJoinLateralAndCasts) {
  system_clock::time_point start_time = BASE_TIME;
  system_clock::time_point end_time = BASE_TIME + seconds{600};
  summary_query query{
      .symbol = stock::NVDA,
      .dry_run = true,
      .start_time = start_time,
      .end_time = end_time};
  reader_internal::built_query built =
      reader_internal::build_trading_summary_sql(query);
  EXPECT_THAT(built.sql, HasSubstr("FULL OUTER JOIN candle_summary"));
  EXPECT_THAT(built.sql, HasSubstr("LEFT JOIN LATERAL"));
  EXPECT_THAT(built.sql, Not(HasSubstr("ARRAY_AGG")));
  EXPECT_THAT(built.sql, HasSubstr("buy_notional"));
  EXPECT_THAT(built.sql, HasSubstr("sell_notional"));
  EXPECT_THAT(built.sql, HasSubstr("::DOUBLE PRECISION"));
  EXPECT_THAT(built.sql, HasSubstr("::BIGINT"));
  EXPECT_THAT(built.sql, HasSubstr("AND symbol = $1"));
  EXPECT_THAT(built.sql, HasSubstr("AND dry_run = $2"));
  EXPECT_THAT(built.sql, HasSubstr("AND executed_at BETWEEN $3 AND $4"));
  EXPECT_THAT(built.sql, HasSubstr("AND opened_at BETWEEN $3 AND $4"));

  ASSERT_EQ(built.params.count(), 4);
  EXPECT_EQ(built.params.types()[0], pg::type_id_for<int32_t>());
  EXPECT_EQ(
      pg::decode_int32(bound_view(built.params, 0), built.params.types()[0]),
      static_cast<int32_t>(stock::NVDA));
  EXPECT_EQ(built.params.types()[1], pg::type_id_for<bool>());
  EXPECT_TRUE(
      pg::decode_bool(bound_view(built.params, 1), built.params.types()[1]));
  EXPECT_EQ(
      built.params.types()[2], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 2), built.params.types()[2]),
      start_time);
  EXPECT_EQ(
      built.params.types()[3], pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(built.params, 3), built.params.types()[3]),
      end_time);
}

TEST(ReaderSqlBuilderTest, BuildsTradingSummaryWithNoAndPartialFilters) {
  summary_query empty_query{};
  reader_internal::built_query empty_built =
      reader_internal::build_trading_summary_sql(empty_query);
  EXPECT_EQ(empty_built.params.count(), 0);
  EXPECT_THAT(empty_built.sql, Not(HasSubstr("$1")));

  summary_query partial_query{
      .dry_run = false,
      .start_time = BASE_TIME,
  };
  reader_internal::built_query partial_built =
      reader_internal::build_trading_summary_sql(partial_query);
  EXPECT_THAT(partial_built.sql, HasSubstr("AND dry_run = $1"));
  EXPECT_THAT(partial_built.sql, HasSubstr("AND executed_at >= $2"));
  EXPECT_THAT(partial_built.sql, HasSubstr("AND opened_at >= $2"));
  EXPECT_THAT(partial_built.sql, Not(HasSubstr("AND symbol =")));
  EXPECT_THAT(partial_built.sql, Not(HasSubstr("<= $")));

  ASSERT_EQ(partial_built.params.count(), 2);
  EXPECT_EQ(partial_built.params.types()[0], pg::type_id_for<bool>());
  EXPECT_FALSE(
      pg::decode_bool(
          bound_view(partial_built.params, 0),
          partial_built.params.types()[0]));
  EXPECT_EQ(
      partial_built.params.types()[1],
      pg::type_id_for<system_clock::time_point>());
  EXPECT_EQ(
      pg::decode_timestamp(
          bound_view(partial_built.params, 1), partial_built.params.types()[1]),
      BASE_TIME);
}

TEST(ReaderSqlBuilderTest, SymbolsMetadataQueriesUseLateralAndReltuples) {
  EXPECT_THAT(reader_internal::symbols_coverage_sql(), HasSubstr("LATERAL"));
  EXPECT_THAT(reader_internal::table_estimates_sql(), HasSubstr("pg_class"));
  EXPECT_THAT(reader_internal::table_estimates_sql(), HasSubstr("reltuples"));
}

TEST(ReaderSqlBuilderTest, ActionsMetadataQuerySelectsEnumActionsOrdered) {
  std::string_view actions_sql = reader_internal::actions_metadata_sql();
  EXPECT_THAT(actions_sql, HasSubstr("FROM enum_actions"));
  EXPECT_THAT(actions_sql, HasSubstr("ORDER BY id ASC"));
}

TEST(ReaderSqlBuilderTest, SchemaMetadataQueryAllowlistsTablesAndExcludesAuth) {
  EXPECT_THAT(
      reader_internal::schema_version_sql(), HasSubstr("FROM howling_version"));

  std::string_view schema_sql = reader_internal::schema_columns_sql();
  EXPECT_THAT(schema_sql, HasSubstr("'candles'"));
  EXPECT_THAT(schema_sql, HasSubstr("'market'"));
  EXPECT_THAT(schema_sql, HasSubstr("'market_hours'"));
  EXPECT_THAT(schema_sql, HasSubstr("'trades'"));
  EXPECT_THAT(schema_sql, HasSubstr("'v_trades'"));
  EXPECT_THAT(schema_sql, HasSubstr("'enum_symbols'"));
  EXPECT_THAT(schema_sql, HasSubstr("'enum_actions'"));
  EXPECT_THAT(schema_sql, HasSubstr("'howling_version'"));
  EXPECT_THAT(schema_sql, Not(HasSubstr("auth_tokens")));
}

TEST(ReaderSqlBuilderTest, BuildsMarketHoursSqlWithDateRangesAndPagination) {
  market_hours_query full_query{
      .start_date = "2026-12-22",
      .end_date = "2026-12-25",
      .order = sort_order::ASCENDING,
      .limit = 10,
      .offset = 2};
  reader_internal::built_query full_built =
      reader_internal::build_market_hours_sql(full_query);
  EXPECT_THAT(full_built.sql, HasSubstr("FROM market_hours"));
  EXPECT_THAT(full_built.sql, HasSubstr("AND market_date BETWEEN $1 AND $2"));
  EXPECT_THAT(
      full_built.sql, HasSubstr("ORDER BY market_date ASC LIMIT $3 OFFSET $4"));
  ASSERT_EQ(full_built.params.count(), 4);
  EXPECT_EQ(bound_view(full_built.params, 0), "2026-12-22");
  EXPECT_EQ(bound_view(full_built.params, 1), "2026-12-25");
  EXPECT_EQ(
      pg::decode_int64(
          bound_view(full_built.params, 2), full_built.params.types()[2]),
      11);
  EXPECT_EQ(
      pg::decode_int64(
          bound_view(full_built.params, 3), full_built.params.types()[3]),
      2);

  market_hours_query start_only{.start_date = "2026-12-23", .limit = 5};
  reader_internal::built_query start_built =
      reader_internal::build_market_hours_sql(start_only);
  EXPECT_THAT(start_built.sql, HasSubstr("AND market_date >= $1"));
  EXPECT_THAT(start_built.sql, HasSubstr("ORDER BY market_date DESC"));

  market_hours_query end_only{.end_date = "2026-12-23", .limit = 5};
  reader_internal::built_query end_built =
      reader_internal::build_market_hours_sql(end_only);
  EXPECT_THAT(end_built.sql, HasSubstr("AND market_date <= $1"));

  market_hours_query bad_limit{.limit = 0};
  EXPECT_THROW(
      (void)reader_internal::build_market_hours_sql(bad_limit),
      std::invalid_argument);
}

} // namespace
} // namespace howling
