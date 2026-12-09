#include "services/db/reader/postgres_reader_db.h"

#include <memory>
#include <stdexcept>
#include <vector>

#include "libpq/libpq-fe.h"
#include "services/db/pg/connection.h"

namespace howling {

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

candle_page postgres_reader_db::read_candles(const candle_query& /*query*/) {
  throw std::logic_error("Not implemented.");
}

market_page
postgres_reader_db::read_market_data(const market_query& /*query*/) {
  throw std::logic_error("Not implemented.");
}

trade_page postgres_reader_db::read_trades(const trade_query& /*query*/) {
  throw std::logic_error("Not implemented.");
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
