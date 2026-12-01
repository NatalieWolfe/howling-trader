#include "services/db/reader/postgres_reader_db.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "libpq/libpq-fe.h"
#include "services/db/pg/connection.h"
#include "services/db/pg/query.h"
#include "services/db/reader/sql_builder.h"

namespace howling {
namespace {

template <typename Page>
void finalize_page(Page& page, int32_t limit) {
  if (page.rows.size() > static_cast<size_t>(limit)) {
    page.has_more = true;
    page.rows.pop_back();
  }
}

} // namespace

struct postgres_reader_db::implementation {
  pg::unique_conn conn;
};

postgres_reader_db::postgres_reader_db(postgres_options options)
    : _implementation{std::make_unique<implementation>()} {
  _implementation->conn = pg::connect(options);
  pg::execute(
      *_implementation->conn,
      R"sql(SET default_transaction_read_only = on)sql");
  pg::execute(*_implementation->conn, R"sql(SET statement_timeout = '10s')sql");
}

postgres_reader_db::~postgres_reader_db() = default;

PGconn& postgres_reader_db::_connection() {
  return *_implementation->conn;
}

bool postgres_reader_db::is_healthy() const {
  if (!_implementation || !_implementation->conn) return false;
  return PQstatus(_implementation->conn.get()) == CONNECTION_OK;
}

void postgres_reader_db::reset() {
  if (!_implementation || !_implementation->conn) return;
  pg::rollback_if_in_transaction(*_implementation->conn);
}

candle_page postgres_reader_db::read_candles(const candle_query& query) {
  reader_internal::built_query built =
      reader_internal::build_candles_sql(query);
  pg::query pg_query{
      *_implementation->conn, built.sql, std::move(built.params)};

  candle_page page;
  while (pg_query.step()) {
    candle_row row;
    int32_t symbol_id = 0;
    if (query.bucket_duration) {
      pg_query.read_all(
          symbol_id,
          row.opened_at,
          row.open,
          row.close,
          row.high,
          row.low,
          row.volume);
      row.duration = *query.bucket_duration;
    } else {
      int64_t duration_us = 0;
      pg_query.read_all(
          symbol_id,
          row.opened_at,
          row.open,
          row.close,
          row.high,
          row.low,
          row.volume,
          duration_us);
      row.duration = std::chrono::microseconds{duration_us};
    }
    row.symbol = static_cast<stock::Symbol>(symbol_id);
    page.rows.push_back(std::move(row));
  }

  finalize_page(page, query.limit);
  return page;
}

market_page postgres_reader_db::read_market_data(const market_query& query) {
  reader_internal::built_query built =
      reader_internal::build_market_data_sql(query);
  pg::query pg_query{
      *_implementation->conn, built.sql, std::move(built.params)};

  market_page page;
  while (pg_query.step()) {
    market_row row;
    int32_t symbol_id = 0;
    pg_query.read_all(
        symbol_id,
        row.emitted_at,
        row.bid,
        row.bid_lots,
        row.ask,
        row.ask_lots,
        row.last,
        row.last_lots);
    row.symbol = static_cast<stock::Symbol>(symbol_id);
    page.rows.push_back(std::move(row));
  }

  finalize_page(page, query.limit);
  return page;
}

trade_page postgres_reader_db::read_trades(const trade_query& query) {
  reader_internal::built_query built = reader_internal::build_trades_sql(query);
  pg::query pg_query{
      *_implementation->conn, built.sql, std::move(built.params)};

  trade_page page;
  while (pg_query.step()) {
    trade_row row;
    int32_t symbol_id = 0;
    int32_t action_id = 0;
    pg_query.read_all(
        row.executed_at,
        symbol_id,
        action_id,
        row.price,
        row.quantity,
        row.confidence,
        row.dry_run);
    row.symbol = static_cast<stock::Symbol>(symbol_id);
    row.action = static_cast<trading::Action>(action_id);
    page.rows.push_back(std::move(row));
  }

  finalize_page(page, query.limit);
  return page;
}

std::vector<trading_summary_row>
postgres_reader_db::read_trading_summary(const summary_query& /*query*/) {
  throw std::logic_error("Not implemented.");
}

symbols_metadata postgres_reader_db::read_symbols_metadata() {
  throw std::logic_error("Not implemented.");
}

std::vector<action_info> postgres_reader_db::read_actions_metadata() {
  throw std::logic_error("Not implemented.");
}

schema_metadata postgres_reader_db::read_schema_metadata() {
  throw std::logic_error("Not implemented.");
}

} // namespace howling
