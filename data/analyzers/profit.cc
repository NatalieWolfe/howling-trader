#include "data/analyzers/profit.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "absl/flags/flag.h"
#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/pricing.h"
#include "trading/trading_state.h"

ABSL_FLAG(double, profit_minimum, 0.1, "Minimum profit potential to look for.");
ABSL_FLAG(double, profit_confidence_scaler, 1.0, "");

namespace howling {

profit_analyzer::profit_analyzer()
    : profit_analyzer(
          options{
              .minimum_profit = absl::GetFlag(FLAGS_profit_minimum),
              .confidence_scaler =
                  absl::GetFlag(FLAGS_profit_confidence_scaler)}) {}

profit_analyzer::profit_analyzer(options opts) : _options{opts} {
  if (!std::isfinite(_options.minimum_profit) ||
      _options.minimum_profit <= 0.0) {
    throw std::invalid_argument(
        "Profit minimum_profit must be finite and positive.");
  }
  if (!std::isfinite(_options.confidence_scaler) ||
      _options.confidence_scaler <= 0.0) {
    throw std::invalid_argument(
        "Profit confidence_scaler must be finite and positive.");
  }
}

decision
profit_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  auto positions_itr = data.positions.find(symbol);
  if (positions_itr == data.positions.end() || positions_itr->second.empty()) {
    return NO_ACTION;
  }

  auto market_itr = data.market.find(symbol);
  if (market_itr == data.market.end() ||
      market_itr->second.one_minute.empty()) {
    return NO_ACTION;
  }

  const double current = sale_price(symbol, data);
  if (!std::isfinite(current)) return NO_ACTION;

  const trading_state::position* lowest_position = nullptr;
  for (const trading_state::position& position : positions_itr->second) {
    if (!lowest_position || position.price < lowest_position->price) {
      lowest_position = &position;
    }
  }
  if (!lowest_position ||
      lowest_position->price + _options.minimum_profit > current) {
    return NO_ACTION;
  }
  const double profit = current - lowest_position->price;
  return {
      .act = action::SELL,
      .confidence = std::clamp(
          (((profit - _options.minimum_profit) / _options.minimum_profit) +
           0.01) *
              _options.confidence_scaler,
          0.0,
          1.0)};
}

} // namespace howling
