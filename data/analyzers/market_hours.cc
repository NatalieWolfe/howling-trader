#include "data/analyzers/market_hours.h"

#include <algorithm>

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

constexpr int OPEN_BUFFER_HOUR = 10;     // 10:00 AM ET.
constexpr double BUY_CUTOFF_TIME = 15.0; // 3:00 PM ET.
constexpr double FORCE_SELL_TIME = 15.5; // 3:30 PM ET.

} // namespace

bool market_hours_analyzer::is_trading_allowed(
    const trading_state& data) const {
  return data.market_is_open() && data.market_hour() >= OPEN_BUFFER_HOUR;
}

decision market_hours_analyzer::analyze(
    stock::Symbol symbol, const trading_state& data) {
  // Do not trade until the market has been open for 30 minutes.
  if (!is_trading_allowed(data)) {
    return {.act = action::HOLD, .confidence = 1.0};
  }

  const int hour = data.market_hour();
  const int minute = data.market_minute();

  const double current_time = static_cast<double>(hour) + (minute / 60.0);
  const double taper_start =
      static_cast<double>(absl::GetFlag(FLAGS_market_hours_exit));

  // No influence during regular mid-day business hours.
  if (current_time < taper_start) return NO_ACTION;

  // Force-liquidate remaining open positions starting at 3:30 PM ET.
  if (current_time >= FORCE_SELL_TIME) {
    return {
        .act = can_sell(symbol, data) ? action::SELL : action::HOLD,
        .confidence = 1.0};
  }

  // After 3:00 PM ET, block all new buys while allowing natural exits.
  if (current_time >= BUY_CUTOFF_TIME) {
    return {.act = action::HOLD, .confidence = 1.0};
  }

  // Taper buy confidence down from taper_start (2:00 PM ET) to 3:00 PM ET.
  const double taper_window = BUY_CUTOFF_TIME - taper_start;
  const double confidence = taper_window <= 0.0
      ? 1.0
      : std::clamp((current_time - taper_start) / taper_window, 0.0, 1.0);
  return {.act = action::HOLD, .confidence = confidence};
}

} // namespace howling
