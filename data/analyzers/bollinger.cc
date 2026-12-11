#include "data/analyzers/bollinger.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer_utils.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {
namespace {

constexpr int MINIMUM_CANDLE_COUNT = 20;

double calculate_confidence(
    double penetration, double stddev, double confidence_scaler) {
  return std::clamp((penetration / stddev) * confidence_scaler, 0.0, 1.0);
}

} // namespace

bollinger_analyzer::bollinger_analyzer(options opts) : _options{opts} {
  if (!std::isfinite(_options.confidence_scaler) ||
      _options.confidence_scaler <= 0.0) {
    throw std::invalid_argument(
        "Bollinger confidence_scaler must be finite and positive.");
  }
}

decision
bollinger_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  const aggregations* market = find_aggregations(symbol, data);
  if (market == nullptr || market->one_minute.size() < MINIMUM_CANDLE_COUNT) {
    // Need a minimum of 20 minutes of data to assess the bands.
    return NO_ACTION;
  }

  const window& band_window = market->twenty_minute(-1);
  if (!std::isfinite(band_window.stddev) || band_window.stddev <= 0.0) {
    return NO_ACTION;
  }

  const Candle& latest_candle = market->one_minute(-1).candle;
  if (latest_candle.high() > band_window.upper_bollinger_band &&
      can_sell(symbol, data)) {
    const double penetration =
        latest_candle.high() - band_window.upper_bollinger_band;
    return {
        .act = action::SELL,
        .confidence = calculate_confidence(
            penetration, band_window.stddev, _options.confidence_scaler)};
  }
  if (latest_candle.low() < band_window.lower_bollinger_band &&
      can_buy(symbol, data)) {
    const double penetration =
        band_window.lower_bollinger_band - latest_candle.low();
    return {
        .act = action::BUY,
        .confidence = calculate_confidence(
            penetration, band_window.stddev, _options.confidence_scaler)};
  }
  return NO_ACTION;
}

} // namespace howling
