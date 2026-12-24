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
 * @brief Builds parameterized PostgreSQL queries with positional `$1..$N`
 * binary parameters.
 *
 * Callers supply SQL containing `$1..$N` placeholders, enumerate bindings via
 * `bind()`, and optionally append standard clauses (`append_equals()`,
 * `append_time_range()`, `append_group_by()`, `append_order_by()`,
 * `append_pagination()`).
 */
class query_builder {
public:
  query_builder() = default;

  /**
   * @brief Constructs a builder initialized with a SQL query or prefix.
   */
  explicit query_builder(std::string_view initial_sql);

  /**
   * @brief Appends a raw SQL fragment to the query under construction.
   */
  query_builder& append(std::string_view sql_fragment);

  /**
   * @brief Binds the next positional binary parameter (`$N`).
   */
  template <typename T>
  query_builder& bind(T&& value) {
    _params.bind(std::forward<T>(value));
    return *this;
  }

  /**
   * @brief Appends `AND <column> = $N` and binds `value` as parameter `$N`.
   */
  template <typename T>
  query_builder& append_equals(std::string_view column, T&& value) {
    _params.bind(std::forward<T>(value));
    _sql += std::format(" AND {} = ${}", column, _params.count());
    return *this;
  }

  /**
   * @brief Returns the number of parameters bound so far.
   */
  [[nodiscard]] int param_count() const noexcept { return _params.count(); }

  /**
   * @brief Appends optional inclusive time-range filters (`BETWEEN` when both
   * bounds are provided, otherwise `>=` or `<=`).
   */
  query_builder& append_time_range(
      std::string_view time_column,
      std::optional<std::chrono::system_clock::time_point> start_time,
      std::optional<std::chrono::system_clock::time_point> end_time);

  /**
   * @brief Appends a `GROUP BY <columns>` clause.
   *
   * @throws std::invalid_argument - When `columns` is empty.
   */
  query_builder& append_group_by(std::string_view columns);

  /**
   * @brief Appends an `ORDER BY <column> <ASC|DESC>` clause.
   *
   * @throws std::invalid_argument - When `column` is empty.
   */
  query_builder& append_order_by(std::string_view column, sort_order order);

  /**
   * @brief Validates pagination bounds and appends `LIMIT $N OFFSET $M`,
   * fetching `limit + 1` rows so callers can detect `has_more`.
   *
   * @throws std::invalid_argument - When `limit <= 0` or `offset < 0`.
   */
  query_builder& append_pagination(int32_t limit, int32_t offset);

  /**
   * @brief Returns the finalized SQL and bound parameters, consuming the
   * builder.
   */
  [[nodiscard]] built_query finish();

private:
  std::string _sql;
  pg::param_binder _params;
};

/**
 * @brief Validates pagination parameters (`limit > 0`, `offset >= 0`).
 *
 * @throws std::invalid_argument - When `limit <= 0` or `offset < 0`.
 */
void validate_pagination(int32_t limit, int32_t offset);

/**
 * @brief Builds parameterized SQL and bound parameters for reading raw or
 * bucketed candles.
 *
 * @throws std::invalid_argument - When pagination or `bucket_duration` is
 *  invalid or would overflow microsecond duration calculations.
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
 * @brief Builds parameterized SQL and bound parameters for reading equity
 * market session hours.
 *
 * @throws std::invalid_argument - When pagination is invalid.
 */
[[nodiscard]] built_query
build_market_hours_sql(const market_hours_query& query);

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
