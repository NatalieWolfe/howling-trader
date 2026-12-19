#pragma once

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Configuration parameters for market hours and late-day tapering.
 */
struct market_hours_options {
  // Opening hour in 24-hour market time after which trading is allowed.
  double open_hour = 10.0;
  // Closing hour in 24-hour market time at which remaining positions liquidate.
  double close_hour = 15.5;
  // Market hour in 24-hour format to begin tapering buy confidence.
  double taper_start_hour = 14.0;
  // Market hour in 24-hour format after which all new buys are blocked.
  double buy_cutoff_hour = 15.0;
};

/**
 * @brief Analyzer looking at the operating time of the market.
 *
 * Emits HOLD (1.0) outside regular market hours and during the opening buffer
 * before `open_hour` (default 10:00 AM ET), NO_ACTION during mid-day operating
 * hours (`open_hour` to `taper_start_hour`), HOLD ramping linearly from 0.0 to
 * 1.0 during the late-day buy taper window (`taper_start_hour` to
 * `buy_cutoff_hour`), HOLD (1.0) during the buy-cutoff wind-down window
 * (`buy_cutoff_hour` to `close_hour`), and SELL (1.0) when holding shares (or
 * HOLD otherwise) starting at `close_hour` (default 3:30 PM ET).
 *
 * Thread-safe: holds only immutable configuration and no mutable state.
 */
class market_hours_analyzer : public analyzer {
public:
  using options = market_hours_options;

  /**
   * @brief Constructs a market hours analyzer using default options and the
   * CLI flag for taper_start_hour.
   *
   * @throws std::invalid_argument - If the flag-derived options violate hour
   *  bounds or ordering constraints.
   */
  market_hours_analyzer();

  /**
   * @brief Constructs a market hours analyzer with explicit options.
   *
   * @param opts Market hours and tapering schedule configuration.
   *
   * @throws std::invalid_argument - If any hour is non-finite or violates
   *  0 <= open_hour < close_hour <= 24 or
   *  0 <= taper_start_hour <= buy_cutoff_hour <= 24.
   */
  explicit market_hours_analyzer(options opts);

  decision analyze(stock::Symbol symbol, const trading_state& data) override;

  /**
   * @brief Returns true when regular market trading is active and past the
   * opening buffer (`open_hour`).
   */
  [[nodiscard]] bool is_trading_allowed(const trading_state& data) const;

private:
  options _options;
};

} // namespace howling
