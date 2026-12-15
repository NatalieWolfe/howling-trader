#pragma once

#include <chrono>
#include <future>
#include <generator>
#include <memory>
#include <optional>
#include <string_view>

#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "services/database.h"
#include "services/db/pg/connection_options.h"
#include "services/db/schema/auth_token.h"
#include "services/db/schema/market_hours.h"
#include "services/security.h"

namespace howling {

class postgres_database : public database {
public:
  postgres_database(security_client& security, postgres_options options);
  ~postgres_database();

  [[nodiscard]] bool is_healthy() const override;

  std::future<void> upgrade_schema(std::string_view app_db_user) override;
  std::future<void> check_schema_version() override;

  std::future<void> save(stock::Symbol symbol, const Candle& candle) override;
  std::future<void> save(const Market& market) override;
  std::future<void> save_trade(const trading::TradeRecord& trade) override;
  std::future<void> save_refresh_token(
      std::string_view service_name, std::string_view token) override;
  std::future<void> save_refresh_token(
      std::string_view service_name,
      std::string_view token,
      std::chrono::system_clock::time_point expires_at) override;

  std::generator<Candle> read_candles(stock::Symbol symbol) override;
  std::generator<Market> read_market(stock::Symbol symbol) override;
  std::generator<trading::TradeRecord>
  read_trades(stock::Symbol symbol) override;

  std::generator<std::variant<Candle, Market>> replay(
      stock::Symbol symbol,
      std::chrono::system_clock::time_point start_at,
      std::chrono::system_clock::time_point end_at) override;

  std::future<std::optional<storage::auth_token>>
  get_auth_token(std::string_view service_name) override;
  std::future<void> save_notice_token(
      std::string_view service_name, std::string_view notice_token) override;

  std::future<void>
  save_market_hours(const storage::market_hours& hours) override;
  std::future<std::optional<storage::market_hours>>
  get_market_hours(std::string_view market_date) override;

private:
  struct implementation;
  std::unique_ptr<implementation> _implementation;

  std::future<void> _prepare_queries();
};

} // namespace howling
