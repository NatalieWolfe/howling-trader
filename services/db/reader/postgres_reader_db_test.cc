#include "services/db/reader/postgres_reader_db.h"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "libpq/libpq-fe.h"
#include "services/db/environment.h"
#include "services/db/pg/connection.h"
#include "services/db/pg/query.h"
#include "services/db/postgres_database.h"
#include "services/mock_security.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {

struct postgres_reader_db_test_peer {
  static PGconn& connection(postgres_reader_db& reader) {
    return reader._connection();
  }
};

namespace {

using ::testing::HasSubstr;
using ::testing::ThrowsMessage;

postgres_options test_postgres_options() {
  return postgres_options{
      .host = absl::GetFlag(FLAGS_pg_host),
      .port = absl::GetFlag(FLAGS_pg_port),
      .user = absl::GetFlag(FLAGS_pg_user),
      .password = absl::GetFlag(FLAGS_pg_password),
      .dbname = absl::GetFlag(FLAGS_pg_database),
      .sslmode = postgres_ssl_mode::DISABLE};
}

class PostgresReaderDbTest : public ::testing::Test {
protected:
  void SetUp() override {
    postgres_options options = test_postgres_options();
    _writer = std::make_unique<postgres_database>(_mock_security, options);
    _writer->upgrade_schema("").get();

    pg::unique_conn admin_conn = pg::connect(options);
    pg::execute(
        *admin_conn, R"sql(TRUNCATE candles, market, trades, auth_tokens)sql");

    _reader = std::make_unique<postgres_reader_db>(options);
  }

  mock_security_client _mock_security;
  std::unique_ptr<postgres_database> _writer;
  std::unique_ptr<postgres_reader_db> _reader;
};

TEST_F(
    PostgresReaderDbTest,
    EnforcesReadOnlyAndStatementTimeoutAndResetsTransactions) {
  ASSERT_TRUE(_reader->is_healthy());
  PGconn& reader_conn = postgres_reader_db_test_peer::connection(*_reader);

  std::string read_only_setting;
  pg::execute_read(
      reader_conn,
      R"sql(SHOW default_transaction_read_only)sql",
      read_only_setting);
  EXPECT_EQ(read_only_setting, "on");

  std::string timeout_setting;
  pg::execute_read(
      reader_conn, R"sql(SHOW statement_timeout)sql", timeout_setting);
  EXPECT_EQ(timeout_setting, "10s");

  // Writes must be rejected by PostgreSQL on the read-only connection.
  EXPECT_THAT(
      [&]() {
        pg::execute(
            reader_conn,
            R"sql(
              INSERT INTO candles (
                symbol, open, close, high, low, volume, opened_at, duration_us
              ) VALUES (1, 1.0, 2.0, 3.0, 0.5, 10, TIMESTAMP '2026-01-01 00:00:00', 60000000)
            )sql");
      },
      ThrowsMessage<std::runtime_error>(HasSubstr("read-only transaction")));

  // Simulate a failed query inside an open transaction, then verify reset()
  // rolls it back cleanly so subsequent reads succeed.
  pg::execute(reader_conn, R"sql(BEGIN)sql");
  PGresult* failed_result = PQexec(&reader_conn, "SELECT 1 / 0");
  ASSERT_NE(failed_result, nullptr);
  EXPECT_EQ(PQresultStatus(failed_result), PGRES_FATAL_ERROR);
  PQclear(failed_result);
  EXPECT_EQ(PQtransactionStatus(&reader_conn), PQTRANS_INERROR);

  _reader->reset();
  EXPECT_EQ(PQtransactionStatus(&reader_conn), PQTRANS_IDLE);

  int32_t probe = 0;
  pg::execute_read(reader_conn, R"sql(SELECT 1)sql", probe);
  EXPECT_EQ(probe, 1);
}

TEST_F(PostgresReaderDbTest, UnimplementedQueriesThrowLogicError) {
  EXPECT_THROW((void)_reader->read_candles(candle_query{}), std::logic_error);
  EXPECT_THROW(
      (void)_reader->read_market_data(market_query{}), std::logic_error);
  EXPECT_THROW((void)_reader->read_trades(trade_query{}), std::logic_error);
  EXPECT_THROW(
      (void)_reader->read_trading_summary(summary_query{}), std::logic_error);
  EXPECT_THROW((void)_reader->read_symbols_metadata(), std::logic_error);
  EXPECT_THROW((void)_reader->read_actions_metadata(), std::logic_error);
  EXPECT_THROW((void)_reader->read_schema_metadata(), std::logic_error);
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  absl::ParseCommandLine(argc, argv);
  return RUN_ALL_TESTS();
}
