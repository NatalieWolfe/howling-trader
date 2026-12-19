#pragma once

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Configuration parameters for the profit-taking analyzer.
 */
struct profit_options {
  // Minimum dollar profit per share required to trigger a SELL.
  double minimum_profit = 0.1;
  // Multiplier applied to normalized profit margin when computing confidence.
  double confidence_scaler = 1.0;
};

/**
 * @brief Advises SELL if the current price of the stock exceeds the lowest
 * acquired position price by at least `minimum_profit`.
 *
 * Thread-safe: holds only immutable configuration and no mutable state.
 */
class profit_analyzer : public analyzer {
public:
  using options = profit_options;

  /**
   * @brief Constructs a profit analyzer using CLI flag defaults.
   *
   * @throws std::invalid_argument - If flag-derived minimum_profit or
   *  confidence_scaler is not finite and positive.
   */
  profit_analyzer();

  /**
   * @brief Constructs a profit analyzer with explicit options.
   *
   * @param opts Profit threshold and confidence scaling configuration.
   *
   * @throws std::invalid_argument - If minimum_profit or confidence_scaler is
   *  not finite and positive.
   */
  explicit profit_analyzer(options opts);

  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  options _options;
};

} // namespace howling
