#include "data/analyzers/macd.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>

#include "absl/flags/flag.h"
#include "containers/vector.h"
#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer_utils.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

ABSL_FLAG(
    double,
    macd_crossover_scaler,
    5.0, // 5x scaler means 0.20 shift is 1.0 confidence.
    "Multiplier on crossover slope to calculate confidence.");

namespace howling {

macd_crossover_analyzer::macd_crossover_analyzer(
    vector<window> aggregations::* period)
    : macd_crossover_analyzer(
          period,
          options{
              .crossover_scaler = absl::GetFlag(FLAGS_macd_crossover_scaler)}) {
}

macd_crossover_analyzer::macd_crossover_analyzer(
    vector<window> aggregations::* period, options opts)
    : _period{period}, _options{opts} {
  if (_period == nullptr) {
    throw std::invalid_argument("MACD aggregation period must not be null.");
  }
  if (!std::isfinite(_options.crossover_scaler) ||
      _options.crossover_scaler <= 0.0) {
    throw std::invalid_argument(
        "MACD crossover_scaler must be finite and positive.");
  }
}

decision macd_crossover_analyzer::analyze(
    stock::Symbol symbol, const trading_state& data) {
  const aggregations* market = find_aggregations(symbol, data);
  if (market == nullptr) return NO_ACTION;

  const vector<window>& period = market->*_period;
  if (period.empty()) return NO_ACTION;

  const int window_size = window_size_for(period);
  if (window_size <= 0 ||
      period.size() < static_cast<std::size_t>(window_size) * 2 ||
      data.market_minute() % window_size != 0) {
    return NO_ACTION;
  }

  const window& current = period(-1);
  const window& previous = period(-window_size - 1);

  const double current_delta =
      current.macd_fast_line - current.macd_signal_line;
  const double previous_delta =
      previous.macd_fast_line - previous.macd_signal_line;
  const double delta_slope = current_delta - previous_delta;

  // Cross under.
  if (current_delta < 0.0 && previous_delta >= 0.0) {
    return {
        .act = can_sell(symbol, data) ? action::SELL : action::HOLD,
        .confidence = std::min(1.0, -delta_slope * _options.crossover_scaler)};
  }
  // Cross over.
  if (current_delta > 0.0 && previous_delta <= 0.0) {
    return {
        .act = can_buy(symbol, data) ? action::BUY : action::HOLD,
        .confidence = std::min(1.0, delta_slope * _options.crossover_scaler)};
  }
  // Building upward momentum.
  if (current_delta > 0.0 && previous_delta > 0.0 && delta_slope > 0.0) {
    return {
        .act = action::HOLD,
        .confidence = std::min(1.0, delta_slope * _options.crossover_scaler)};
  }
  // Not enough signal to advise.
  return NO_ACTION;
}

} // namespace howling
