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

#include "data/trade.pb.h"

namespace howling::reader_internal {
namespace {

constexpr int64_t MICROSECONDS_PER_SECOND = 1'000'000;
constexpr int64_t MAX_BUCKET_SECONDS =
    std::numeric_limits<int64_t>::max() / MICROSECONDS_PER_SECOND;

constexpr int32_t HOLD_ACTION_ID =
    static_cast<int32_t>(howling::trading::Action::HOLD);
constexpr int32_t BUY_ACTION_ID =
    static_cast<int32_t>(howling::trading::Action::BUY);
constexpr int32_t SELL_ACTION_ID =
    static_cast<int32_t>(howling::trading::Action::SELL);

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
  if (!query.carry_forward) {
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

  query_builder builder{R"sql(
    WITH page AS (
      SELECT
        symbol, emitted_at, bid, bid_lots, ask, ask_lots, last, last_lots
      FROM market
      WHERE symbol = $1)sql"};
  builder.bind(static_cast<int32_t>(query.symbol))
      .append_time_range("emitted_at", query.start_time, query.end_time)
      .append_order_by("emitted_at", query.order)
      .append_pagination(query.limit, query.offset);
  builder.append(
      std::format(
          R"sql(
    ),
    seed AS (
      SELECT
        (SELECT m.bid FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.bid > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS bid,
        (SELECT m.bid_lots FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.bid_lots > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS bid_lots,
        (SELECT m.ask FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.ask > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS ask,
        (SELECT m.ask_lots FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.ask_lots > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS ask_lots,
        (SELECT m.last FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.last > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS last,
        (SELECT m.last_lots FROM market m
          WHERE m.symbol = $1 AND m.emitted_at < b.min_ts AND m.last_lots > 0
          ORDER BY m.emitted_at DESC LIMIT 1) AS last_lots
      FROM (SELECT MIN(emitted_at) AS min_ts FROM page) b
    ),
    grouped AS (
      SELECT
        p.symbol,
        p.emitted_at,
        p.bid,
        p.bid_lots,
        p.ask,
        p.ask_lots,
        p.last,
        p.last_lots,
        COUNT(*) FILTER (WHERE p.bid > 0)
          OVER (ORDER BY p.emitted_at ASC) AS bid_grp,
        COUNT(*) FILTER (WHERE p.bid_lots > 0)
          OVER (ORDER BY p.emitted_at ASC) AS bid_lots_grp,
        COUNT(*) FILTER (WHERE p.ask > 0)
          OVER (ORDER BY p.emitted_at ASC) AS ask_grp,
        COUNT(*) FILTER (WHERE p.ask_lots > 0)
          OVER (ORDER BY p.emitted_at ASC) AS ask_lots_grp,
        COUNT(*) FILTER (WHERE p.last > 0)
          OVER (ORDER BY p.emitted_at ASC) AS last_grp,
        COUNT(*) FILTER (WHERE p.last_lots > 0)
          OVER (ORDER BY p.emitted_at ASC) AS last_lots_grp
      FROM page p
    )
    SELECT
      g.symbol,
      g.emitted_at,
      COALESCE(
        CASE WHEN g.bid_grp > 0 THEN
          FIRST_VALUE(g.bid)
            OVER (PARTITION BY g.bid_grp ORDER BY g.emitted_at ASC)
        END,
        s.bid,
        0.0
      )::DOUBLE PRECISION AS bid,
      COALESCE(
        CASE WHEN g.bid_lots_grp > 0 THEN
          FIRST_VALUE(g.bid_lots)
            OVER (PARTITION BY g.bid_lots_grp ORDER BY g.emitted_at ASC)
        END,
        s.bid_lots,
        0
      )::BIGINT AS bid_lots,
      COALESCE(
        CASE WHEN g.ask_grp > 0 THEN
          FIRST_VALUE(g.ask)
            OVER (PARTITION BY g.ask_grp ORDER BY g.emitted_at ASC)
        END,
        s.ask,
        0.0
      )::DOUBLE PRECISION AS ask,
      COALESCE(
        CASE WHEN g.ask_lots_grp > 0 THEN
          FIRST_VALUE(g.ask_lots)
            OVER (PARTITION BY g.ask_lots_grp ORDER BY g.emitted_at ASC)
        END,
        s.ask_lots,
        0
      )::BIGINT AS ask_lots,
      COALESCE(
        CASE WHEN g.last_grp > 0 THEN
          FIRST_VALUE(g.last)
            OVER (PARTITION BY g.last_grp ORDER BY g.emitted_at ASC)
        END,
        s.last,
        0.0
      )::DOUBLE PRECISION AS last,
      COALESCE(
        CASE WHEN g.last_lots_grp > 0 THEN
          FIRST_VALUE(g.last_lots)
            OVER (PARTITION BY g.last_lots_grp ORDER BY g.emitted_at ASC)
        END,
        s.last_lots,
        0
      )::BIGINT AS last_lots
    FROM grouped g
    CROSS JOIN seed s
    ORDER BY g.emitted_at {0})sql",
          order_direction(query.order)));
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

built_query build_trading_summary_sql(const summary_query& query) {
  query_builder builder;
  std::string trade_where = "WHERE TRUE";
  std::string candle_where = "WHERE TRUE";
  std::string candle_time_filter;

  if (query.symbol) {
    builder.bind(static_cast<int32_t>(*query.symbol));
    const int symbol_param = builder.param_count();
    trade_where += std::format(" AND symbol = ${}", symbol_param);
    candle_where += std::format(" AND symbol = ${}", symbol_param);
  }
  if (query.dry_run) {
    builder.bind(*query.dry_run);
    trade_where += std::format(" AND dry_run = ${}", builder.param_count());
  }
  if (query.start_time && query.end_time) {
    builder.bind(*query.start_time);
    const int start_param = builder.param_count();
    builder.bind(*query.end_time);
    const int end_param = builder.param_count();
    trade_where += std::format(
        " AND executed_at BETWEEN ${} AND ${}", start_param, end_param);
    const std::string candle_between = std::format(
        " AND opened_at BETWEEN ${} AND ${}", start_param, end_param);
    candle_where += candle_between;
    candle_time_filter += candle_between;
  } else if (query.start_time) {
    builder.bind(*query.start_time);
    const int start_param = builder.param_count();
    trade_where += std::format(" AND executed_at >= ${}", start_param);
    candle_where += std::format(" AND opened_at >= ${}", start_param);
    candle_time_filter += std::format(" AND opened_at >= ${}", start_param);
  } else if (query.end_time) {
    builder.bind(*query.end_time);
    const int end_param = builder.param_count();
    trade_where += std::format(" AND executed_at <= ${}", end_param);
    candle_where += std::format(" AND opened_at <= ${}", end_param);
    candle_time_filter += std::format(" AND opened_at <= ${}", end_param);
  }

  builder.append(
      std::format(
          R"sql(
        WITH trade_summary AS (
          SELECT
            symbol,
            COUNT(*)::BIGINT AS total_trades,
            COUNT(*) FILTER (WHERE action = {3})::BIGINT AS buy_count,
            COUNT(*) FILTER (WHERE action = {4})::BIGINT AS sell_count,
            COUNT(*) FILTER (WHERE action = {5})::BIGINT AS hold_count,
            COALESCE(SUM(quantity) FILTER (WHERE action = {3}), 0)::BIGINT
              AS buy_quantity,
            COALESCE(SUM(quantity) FILTER (WHERE action = {4}), 0)::BIGINT
              AS sell_quantity,
            COALESCE(
              SUM(price * quantity) FILTER (WHERE action = {3}), 0
            )::DOUBLE PRECISION AS buy_notional,
            COALESCE(
              SUM(price * quantity) FILTER (WHERE action = {4}), 0
            )::DOUBLE PRECISION AS sell_notional,
            COUNT(*) FILTER (WHERE dry_run)::BIGINT AS dry_run_count,
            COUNT(*) FILTER (WHERE NOT dry_run)::BIGINT AS live_count,
            AVG(confidence)::DOUBLE PRECISION AS avg_confidence,
            MIN(executed_at) AS first_trade_at,
            MAX(executed_at) AS last_trade_at
          FROM trades
          {0}
          GROUP BY symbol
        ),
        candle_summary AS (
          SELECT
            symbol,
            COUNT(*)::BIGINT AS candle_count,
            MAX(high)::DOUBLE PRECISION AS high,
            MIN(low)::DOUBLE PRECISION AS low,
            COALESCE(SUM(volume), 0)::BIGINT AS total_volume
          FROM candles
          {1}
          GROUP BY symbol
        )
        SELECT
          COALESCE(trade_summary.symbol, candle_summary.symbol) AS symbol_id,
          COALESCE(trade_summary.total_trades, 0)::BIGINT AS total_trades,
          COALESCE(trade_summary.buy_count, 0)::BIGINT AS buy_count,
          COALESCE(trade_summary.sell_count, 0)::BIGINT AS sell_count,
          COALESCE(trade_summary.hold_count, 0)::BIGINT AS hold_count,
          COALESCE(trade_summary.buy_quantity, 0)::BIGINT AS buy_quantity,
          COALESCE(trade_summary.sell_quantity, 0)::BIGINT AS sell_quantity,
          COALESCE(trade_summary.buy_notional, 0)::DOUBLE PRECISION
            AS buy_notional,
          COALESCE(trade_summary.sell_notional, 0)::DOUBLE PRECISION
            AS sell_notional,
          COALESCE(trade_summary.dry_run_count, 0)::BIGINT AS dry_run_count,
          COALESCE(trade_summary.live_count, 0)::BIGINT AS live_count,
          trade_summary.avg_confidence,
          trade_summary.first_trade_at,
          trade_summary.last_trade_at,
          COALESCE(candle_summary.candle_count, 0)::BIGINT AS candle_count,
          first_candle.open,
          last_candle.close,
          candle_summary.high,
          candle_summary.low,
          COALESCE(candle_summary.total_volume, 0)::BIGINT AS total_volume
        FROM trade_summary
        FULL OUTER JOIN candle_summary
          ON trade_summary.symbol = candle_summary.symbol
        LEFT JOIN LATERAL (
          SELECT open::DOUBLE PRECISION AS open
          FROM candles
          WHERE symbol = candle_summary.symbol {2}
          ORDER BY opened_at ASC
          LIMIT 1
        ) first_candle ON TRUE
        LEFT JOIN LATERAL (
          SELECT close::DOUBLE PRECISION AS close
          FROM candles
          WHERE symbol = candle_summary.symbol {2}
          ORDER BY opened_at DESC
          LIMIT 1
        ) last_candle ON TRUE
        ORDER BY symbol_id ASC)sql",
          trade_where,
          candle_where,
          candle_time_filter,
          BUY_ACTION_ID,
          SELL_ACTION_ID,
          HOLD_ACTION_ID));
  return builder.finish();
}

std::string_view symbols_coverage_sql() {
  return R"sql(
    SELECT
      enum_symbols.id,
      enum_symbols.name::TEXT,
      first_candle.opened_at,
      last_candle.opened_at,
      first_market.emitted_at,
      last_market.emitted_at,
      first_trade.executed_at,
      last_trade.executed_at,
      COALESCE(trade_counts.trade_count, 0)::BIGINT
    FROM enum_symbols
    LEFT JOIN LATERAL (
      SELECT opened_at FROM candles
      WHERE symbol = enum_symbols.id ORDER BY opened_at ASC LIMIT 1
    ) first_candle ON TRUE
    LEFT JOIN LATERAL (
      SELECT opened_at FROM candles
      WHERE symbol = enum_symbols.id ORDER BY opened_at DESC LIMIT 1
    ) last_candle ON TRUE
    LEFT JOIN LATERAL (
      SELECT emitted_at FROM market
      WHERE symbol = enum_symbols.id ORDER BY emitted_at ASC LIMIT 1
    ) first_market ON TRUE
    LEFT JOIN LATERAL (
      SELECT emitted_at FROM market
      WHERE symbol = enum_symbols.id ORDER BY emitted_at DESC LIMIT 1
    ) last_market ON TRUE
    LEFT JOIN LATERAL (
      SELECT executed_at FROM trades
      WHERE symbol = enum_symbols.id ORDER BY executed_at ASC LIMIT 1
    ) first_trade ON TRUE
    LEFT JOIN LATERAL (
      SELECT executed_at FROM trades
      WHERE symbol = enum_symbols.id ORDER BY executed_at DESC LIMIT 1
    ) last_trade ON TRUE
    LEFT JOIN LATERAL (
      SELECT COUNT(*)::BIGINT AS trade_count
      FROM trades
      WHERE symbol = enum_symbols.id
    ) trade_counts ON TRUE
    ORDER BY enum_symbols.id ASC)sql";
}

std::string_view table_estimates_sql() {
  return R"sql(
    SELECT
      relname::TEXT,
      GREATEST(reltuples, 0)::BIGINT
    FROM pg_class
    WHERE relname IN ('candles', 'market', 'trades')
      AND relnamespace = 'public'::regnamespace
    ORDER BY relname ASC)sql";
}

std::string_view actions_metadata_sql() {
  return R"sql(
    SELECT id, name::TEXT
    FROM enum_actions
    ORDER BY id ASC)sql";
}

std::string_view schema_version_sql() {
  return R"sql(
    SELECT v
    FROM howling_version
    LIMIT 1)sql";
}

std::string_view schema_columns_sql() {
  return R"sql(
    SELECT
      table_name::TEXT,
      column_name::TEXT,
      data_type::TEXT,
      (is_nullable = 'YES') AS is_nullable
    FROM information_schema.columns
    WHERE table_schema = 'public'
      AND table_name IN (
        'candles',
        'market',
        'trades',
        'v_trades',
        'enum_symbols',
        'enum_actions',
        'howling_version'
      )
    ORDER BY table_name ASC, ordinal_position ASC)sql";
}

} // namespace howling::reader_internal
