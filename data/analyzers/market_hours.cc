#include "data/analyzers/market_hours.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "absl/flags/flag.h"
#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

ABSL_FLAG(
    int,
    market_hours_exit,
    14,
    "Hour of day (ET) to begin tapering late-day buy confidence.");

namespace howling {
namespace {

// Returns the current market time of day as fractional hours.
double current_market_hour(const trading_state& data) {
  return static_cast<double>(data.market_hour()) +
      (static_cast<double>(data.market_minute()) / 60.0);
}

} // namespace

market_hours_analyzer::market_hours_analyzer()
    : market_hours_analyzer(
          options{
              .taper_start_hour = static_cast<double>(
                  absl::GetFlag(FLAGS_market_hours_exit))}) {}

market_hours_analyzer::market_hours_analyzer(options opts) : _options{opts} {
  if (!std::isfinite(_options.open_hour) ||
      !std::isfinite(_options.close_hour) ||
      !std::isfinite(_options.taper_start_hour) ||
      !std::isfinite(_options.buy_cutoff_hour)) {
    throw std::invalid_argument("MarketHours hours must be finite.");
  }
  if (_options.open_hour < 0.0 || _options.open_hour >= 24.0 ||
      _options.close_hour <= 0.0 || _options.close_hour > 24.0 ||
      _options.open_hour >= _options.close_hour) {
    throw std::invalid_argument(
        "MarketHours must satisfy 0.0 <= open_hour < close_hour <= 24.0.");
  }
  if (_options.taper_start_hour < 0.0 ||
      _options.taper_start_hour > _options.buy_cutoff_hour ||
      _options.buy_cutoff_hour > 24.0) {
    throw std::invalid_argument(
        "MarketHours must satisfy "
        "0.0 <= taper_start_hour <= buy_cutoff_hour <= 24.0.");
  }
}

bool market_hours_analyzer::is_trading_allowed(
    const trading_state& data) const {
  return data.market_is_open() &&
      current_market_hour(data) >= _options.open_hour;
}

decision market_hours_analyzer::analyze(
    stock::Symbol symbol, const trading_state& data) {
  // Do not trade outside market hours or before open_hour.
  if (!is_trading_allowed(data)) {
    return {.act = action::HOLD, .confidence = 1.0};
  }

  const double current_time = current_market_hour(data);

  // Force-liquidate remaining open positions starting at close_hour.
  if (current_time >= _options.close_hour) {
    return {
        .act = can_sell(symbol, data) ? action::SELL : action::HOLD,
        .confidence = 1.0};
  }

  // No influence during regular mid-day business hours.
  if (current_time < _options.taper_start_hour) return NO_ACTION;

  // After buy_cutoff_hour, block all new buys while allowing natural exits.
  if (current_time >= _options.buy_cutoff_hour) {
    return {.act = action::HOLD, .confidence = 1.0};
  }

  // Taper buy confidence down from taper_start_hour to buy_cutoff_hour.
  const double taper_window =
      _options.buy_cutoff_hour - _options.taper_start_hour;
  const double confidence = taper_window <= 0.0
      ? 1.0
      : std::clamp(
            (current_time - _options.taper_start_hour) / taper_window,
            0.0,
            1.0);
  return {.act = action::HOLD, .confidence = confidence};
}

} // namespace howling
