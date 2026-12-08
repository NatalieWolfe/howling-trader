#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "api/schwab.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "trading/metrics.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Executes buy and sell orders against cached market quotes.
 *
 * Thread safety:
 * - `_market` is internally synchronized via `_market_mutex`:
 *   `update_market()` may be called concurrently with `buy()` and `sell()`
 *   from separate threads.
 * - `buy()` and `sell()` mutate caller-owned `trading_state&` and `metrics&`
 *   and remain thread-compatible with respect to those references (must not be
 *   called concurrently with each other without external synchronization).
 */
class executor {
public:
  struct enable_real_money_t {};
  struct disable_real_money_t {};
  static constexpr enable_real_money_t enable_real_money{};
  static constexpr disable_real_money_t disable_real_money{};

  explicit executor(
      trading_state& state, disable_real_money_t = disable_real_money)
      : _state{state}, _enable_real_money{false} {}
  explicit executor(trading_state& state, enable_real_money_t);

  std::optional<trading_state::position> buy(stock::Symbol symbol, metrics& m);
  std::optional<trading_state::position> sell(stock::Symbol symbol, metrics& m);

  void update_market(const Market& market);

private:
  trading_state& _state;
  std::optional<schwab::api_connection> _conn;
  mutable std::mutex _market_mutex;
  std::unordered_map<stock::Symbol, Market> _market;
  bool _enable_real_money;
};

} // namespace howling
