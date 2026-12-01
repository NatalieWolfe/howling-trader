#pragma once

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "services/db/pg/param_binder.h"
#include "services/db/reader/reader_db.h"

namespace howling::reader_internal {

/**
 * @brief Parameterized SQL paired with its exact bound binary parameters.
 */
struct built_query {
  std::string sql;
  pg::param_binder params;
};

/**
 * @brief Accumulates positional $N SQL placeholders alongside binary params.
 */
class query_builder {
public:
  template <typename T>
  [[nodiscard]] std::string bind(T&& value) {
    _params.bind(std::forward<T>(value));
    return std::format("${}", _params.count());
  }

  [[nodiscard]] built_query finish(std::string sql) {
    return built_query{
        .sql = std::move(sql),
        .params = std::move(_params),
    };
  }

private:
  pg::param_binder _params;
};

/**
 * @brief Validates pagination parameters (limit > 0, offset >= 0).
 *
 * @throws std::invalid_argument if limit <= 0 or offset < 0.
 */
void validate_pagination(int32_t limit, int32_t offset);

/**
 * @brief Appends optional inclusive time-range filters, GROUP BY, ORDER BY,
 * LIMIT (limit + 1), and OFFSET clauses to a query being constructed.
 */
void append_time_range_and_pagination(
    std::string& sql,
    query_builder& builder,
    std::string_view time_column,
    const std::optional<std::chrono::system_clock::time_point>& start_time,
    const std::optional<std::chrono::system_clock::time_point>& end_time,
    std::string_view group_by_clause,
    std::string_view order_column,
    sort_order order,
    int32_t limit,
    int32_t offset);

/**
 * @brief Builds parameterized SQL and bound parameters for reading raw or
 * bucketed candles.
 *
 * @throws std::invalid_argument if pagination or bucket_seconds is invalid or
 *   would overflow microsecond duration calculations.
 */
[[nodiscard]] built_query build_candles_sql(const candle_query& query);

/**
 * @brief Builds parameterized SQL and bound parameters for reading market
 * ticks.
 *
 * @throws std::invalid_argument if pagination is invalid.
 */
[[nodiscard]] built_query build_market_data_sql(const market_query& query);

/**
 * @brief Builds parameterized SQL and bound parameters for reading trades
 * using index-friendly integer predicates on the trades table.
 *
 * @throws std::invalid_argument if pagination is invalid.
 */
[[nodiscard]] built_query build_trades_sql(const trade_query& query);

/**
 * @brief Builds parameterized SQL and bound parameters for per-symbol trading
 * and candle summaries.
 */
[[nodiscard]] built_query build_trading_summary_sql(const summary_query& query);

/**
 * @brief Returns SQL for per-symbol timestamp bounds and exact trade counts
 * using LATERAL index lookups.
 */
[[nodiscard]] std::string_view symbols_coverage_sql();

/**
 * @brief Returns SQL for approximate table row counts from pg_class.reltuples.
 */
[[nodiscard]] std::string_view table_estimates_sql();

/**
 * @brief Returns SQL for reading enum_actions metadata.
 */
[[nodiscard]] std::string_view actions_metadata_sql();

/**
 * @brief Returns SQL for reading the current schema version.
 */
[[nodiscard]] std::string_view schema_version_sql();

/**
 * @brief Returns SQL for reading allowlisted table/column metadata from
 * information_schema.columns.
 */
[[nodiscard]] std::string_view schema_columns_sql();

} // namespace howling::reader_internal
