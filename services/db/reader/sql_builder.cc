#include "services/db/reader/sql_builder.h"

#include <chrono>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace howling::reader_internal {
namespace {

constexpr int64_t MICROSECONDS_PER_SECOND = 1'000'000;
constexpr int64_t MAX_BUCKET_SECONDS =
    std::numeric_limits<int64_t>::max() / MICROSECONDS_PER_SECOND;

std::string_view order_direction(sort_order order) {
  return order == sort_order::ASCENDING ? "ASC" : "DESC";
}

} // namespace

void validate_pagination(int32_t limit, int32_t offset) {
  if (limit <= 0) {
    throw std::invalid_argument("Query limit must be greater than zero.");
  }
  if (offset < 0) {
    throw std::invalid_argument("Query offset must be non-negative.");
  }
}

query_builder::query_builder(std::string_view initial_sql)
    : _sql{initial_sql} {}

query_builder& query_builder::append(std::string_view sql_fragment) {
  _sql.append(sql_fragment);
  return *this;
}

query_builder& query_builder::append_time_range(
    std::string_view time_column,
    std::optional<std::chrono::system_clock::time_point> start_time,
    std::optional<std::chrono::system_clock::time_point> end_time) {
  if (start_time && end_time) {
    bind(*start_time);
    const int start_param = _params.count();
    bind(*end_time);
    const int end_param = _params.count();
    _sql += std::format(
        " AND {} BETWEEN ${} AND ${}", time_column, start_param, end_param);
  } else if (start_time) {
    bind(*start_time);
    _sql += std::format(" AND {} >= ${}", time_column, _params.count());
  } else if (end_time) {
    bind(*end_time);
    _sql += std::format(" AND {} <= ${}", time_column, _params.count());
  }
  return *this;
}

query_builder& query_builder::append_group_by(std::string_view columns) {
  if (columns.empty()) {
    throw std::invalid_argument("GROUP BY columns must not be empty.");
  }
  _sql += std::format(" GROUP BY {}", columns);
  return *this;
}

query_builder&
query_builder::append_order_by(std::string_view column, sort_order order) {
  if (column.empty()) {
    throw std::invalid_argument("ORDER BY column must not be empty.");
  }
  _sql += std::format(" ORDER BY {} {}", column, order_direction(order));
  return *this;
}

query_builder& query_builder::append_pagination(int32_t limit, int32_t offset) {
  validate_pagination(limit, offset);
  bind(static_cast<int64_t>(limit) + 1);
  const int limit_param = _params.count();
  bind(static_cast<int64_t>(offset));
  const int offset_param = _params.count();
  _sql += std::format(" LIMIT ${} OFFSET ${}", limit_param, offset_param);
  return *this;
}

built_query query_builder::finish() {
  return built_query{
      .sql = std::move(_sql),
      .params = std::move(_params),
  };
}

built_query build_candles_sql(const candle_query& query) {
  if (query.bucket_duration) {
    const int64_t bucket_seconds = query.bucket_duration->count();
    if (bucket_seconds <= 0) {
      throw std::invalid_argument("bucket_duration must be greater than zero.");
    }
    if (bucket_seconds > MAX_BUCKET_SECONDS) {
      throw std::invalid_argument(
          "bucket_duration exceeds maximum representable duration.");
    }

    query_builder builder{R"sql(
      SELECT
        symbol,
        date_bin(
          make_interval(secs => $1::DOUBLE PRECISION),
          opened_at,
          TIMESTAMP '1970-01-01 00:00:00'
        ) AS bin_opened_at,
        (ARRAY_AGG(open ORDER BY opened_at ASC))[1]::DOUBLE PRECISION AS open,
        (ARRAY_AGG(close ORDER BY opened_at DESC))[1]::DOUBLE PRECISION
          AS close,
        MAX(high)::DOUBLE PRECISION AS high,
        MIN(low)::DOUBLE PRECISION AS low,
        COALESCE(SUM(volume), 0)::BIGINT AS volume
      FROM candles
      WHERE symbol = $2)sql"};
    builder.bind(bucket_seconds)
        .bind(static_cast<int32_t>(query.symbol))
        .append_time_range("opened_at", query.start_time, query.end_time)
        .append_group_by("symbol, bin_opened_at")
        .append_order_by("bin_opened_at", query.order)
        .append_pagination(query.limit, query.offset);
    return builder.finish();
  }

  query_builder builder{R"sql(
    SELECT
      symbol, opened_at, open, close, high, low, volume, duration_us
    FROM candles
    WHERE symbol = $1)sql"};
  builder.bind(static_cast<int32_t>(query.symbol))
      .append_time_range("opened_at", query.start_time, query.end_time)
      .append_order_by("opened_at", query.order)
      .append_pagination(query.limit, query.offset);
  return builder.finish();
}

built_query build_market_data_sql(const market_query& query) {
  query_builder builder{R"sql(
    SELECT
      symbol, emitted_at, bid, bid_lots, ask, ask_lots, last, last_lots
    FROM market
    WHERE symbol = $1)sql"};
  builder.bind(static_cast<int32_t>(query.symbol))
      .append_time_range("emitted_at", query.start_time, query.end_time)
      .append_order_by("emitted_at", query.order)
      .append_pagination(query.limit, query.offset);
  return builder.finish();
}

built_query build_trades_sql(const trade_query& query) {
  query_builder builder{R"sql(
    SELECT
      executed_at,
      symbol,
      action,
      price,
      quantity,
      confidence,
      dry_run
    FROM trades
    WHERE TRUE)sql"};
  if (query.symbol) {
    builder.append_equals("symbol", static_cast<int32_t>(*query.symbol));
  }
  if (query.action) {
    builder.append_equals("action", static_cast<int32_t>(*query.action));
  }
  if (query.dry_run) builder.append_equals("dry_run", *query.dry_run);
  builder.append_time_range("executed_at", query.start_time, query.end_time)
      .append_order_by("executed_at", query.order)
      .append_pagination(query.limit, query.offset);
  return builder.finish();
}

} // namespace howling::reader_internal
