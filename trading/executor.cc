#include "trading/executor.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <mutex>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "environment/configuration.h"
#include "trading/metrics.h"

ABSL_FLAG(
    double,
    max_fund_use,
    0.25,
    "Maximum percentage of initial funds to use at any one point.");
ABSL_FLAG(
    double,
    max_individual_buy_size,
    0.1,
    "Maximum percentage of available funds to use for any one buy order.");

namespace howling {
namespace {

void check_real_money_flag() {
  static int x = ([]() {
    if (absl::GetFlag(FLAGS_use_real_money)) {
      if (!absl::GetFlag(FLAGS_headless)) {
        std::cout << "Confirm use of real money for trading? [y/N] ";
        std::string confirmation;
        std::cin >> confirmation;
        if (confirmation != "y" && confirmation != "Y") {
          std::cout << "Real money not confirmed." << std::endl;
          std::exit(1);
        }
      }
      std::cout << "WARNING: USING REAL MONEY" << std::endl;
      std::cerr << "j/k not implemented yet lolol" << std::endl;
      std::exit(1);
    }
    return 0;
  })();
}

int get_buy_quantity(const trading_state& state, double price) {
  if (!std::isfinite(price) || price <= 0.0) return 0;

  double max_buy_price =
      state.available_funds * absl::GetFlag(FLAGS_max_individual_buy_size);
  double utilized_funds =
      std::max(0.0, state.initial_funds - state.available_funds);
  double available_for_use =
      (state.initial_funds * absl::GetFlag(FLAGS_max_fund_use)) -
      utilized_funds;
  double purchase_target = std::min(max_buy_price, available_for_use);

  return std::max<int>(0, purchase_target / price);
}

} // namespace

executor::executor(trading_state& state, enable_real_money_t)
    : _state{state}, _enable_real_money{true} {
  check_real_money_flag();
  if (!absl::GetFlag(FLAGS_use_real_money)) {
    LOG(WARNING)
        << "Real money trading enabled, but --use_real_money is false. "
           "No trades will be executed.";
  } else {
    _conn.emplace();
  }
}

std::optional<trading_state::position>
executor::buy(stock::Symbol symbol, metrics& m) {
  double share_price = 0.0;
  {
    std::lock_guard lock{_market_mutex};
    auto market_itr = _market.find(symbol);
    if (market_itr == _market.end()) return std::nullopt;
    share_price = market_itr->second.ask();
  }
  if (!std::isfinite(share_price) || share_price <= 0.0) return std::nullopt;

  int buy_quantity = get_buy_quantity(_state, share_price);
  if (buy_quantity == 0) return std::nullopt;

  if (!_enable_real_money || !absl::GetFlag(FLAGS_use_real_money)) {
    _state.positions[symbol].push_back(
        {.symbol = symbol, .price = share_price, .quantity = buy_quantity});
    _state.available_funds -= share_price * buy_quantity;
    return _state.positions[symbol].back();
  }
  std::cerr << "Buying with real money is not implemented.";
  std::exit(1); // Not implemented.

  // TODO: Inject a TRAILING_STOP as well.
  // TODO: Adjust available funds.

  if (!_conn) _conn.emplace();
  _conn->place_buy(
      {.account_id = _state.account_id,
       .symbol = symbol,
       .price = share_price,
       .quantity = buy_quantity});
}

std::optional<trading_state::position>
executor::sell(stock::Symbol symbol, metrics& m) {
  double share_price = 0.0;
  {
    std::lock_guard lock{_market_mutex};
    auto market_itr = _market.find(symbol);
    if (market_itr == _market.end()) return std::nullopt;
    share_price = market_itr->second.bid();
  }
  if (!std::isfinite(share_price) || share_price <= 0.0) return std::nullopt;

  auto positions_itr = _state.positions.find(symbol);
  if (positions_itr == _state.positions.end()) return std::nullopt;

  int sell_quantity = 0;
  for (const trading_state::position& position : positions_itr->second) {
    ++m.sales;
    if (share_price > position.price) ++m.profitable_sales;
    sell_quantity += position.quantity;
  }
  if (sell_quantity == 0) return std::nullopt;

  if (!_enable_real_money || !absl::GetFlag(FLAGS_use_real_money)) {
    positions_itr->second.clear();
    _state.available_funds += share_price * sell_quantity;
    return trading_state::position{
        .symbol = symbol, .price = share_price, .quantity = sell_quantity};
  }
  std::cerr << "Selling with real money is not implemented.";
  std::exit(1); // Not implemented.

  if (!_conn) _conn.emplace();
  _conn->place_sell(
      {.account_id = _state.account_id,
       .symbol = symbol,
       .price = share_price,
       .quantity = sell_quantity});
}

void executor::update_market(const Market& market) {
  std::lock_guard lock{_market_mutex};
  Market& cached = _market[market.symbol()];
  cached.set_symbol(market.symbol());
  if (std::isfinite(market.bid()) && market.bid() > 0.0) {
    cached.set_bid(market.bid());
  }
  if (market.bid_lots() > 0) cached.set_bid_lots(market.bid_lots());
  if (std::isfinite(market.ask()) && market.ask() > 0.0) {
    cached.set_ask(market.ask());
  }
  if (market.ask_lots() > 0) cached.set_ask_lots(market.ask_lots());
  if (std::isfinite(market.last()) && market.last() > 0.0) {
    cached.set_last(market.last());
  }
  if (market.last_lots() > 0) cached.set_last_lots(market.last_lots());
  *cached.mutable_emitted_at() = market.emitted_at();
}

} // namespace howling
