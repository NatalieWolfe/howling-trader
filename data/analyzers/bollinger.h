#pragma once

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Configuration parameters for the Bollinger Bands analyzer.
 */
struct bollinger_options {
  // Multiplier applied to standard-deviation distance beyond the 2-stddev
  // Bollinger band when computing confidence in (0.0, 1.0]. Default 1.0 reaches
  // full confidence at 1 stddev beyond the band (3 stddev from the mean).
  double confidence_scaler = 1.0;
};

/**
 * @brief Watches for price movements outside of the 20-minute Bollinger bands.
 *
 * Emits SELL (when able to sell) when candle high exceeds the upper band and
 * BUY (when able to buy) when candle low falls below the lower band, with
 * continuous confidence scaled by penetration depth relative to the 20-minute
 * standard deviation.
 *
 * Thread-safe: holds only immutable configuration and no mutable state.
 */
class bollinger_analyzer : public analyzer {
public:
  using options = bollinger_options;

  /**
   * @brief Constructs a Bollinger Bands analyzer with the given options.
   *
   * @param opts Confidence scaling configuration.
   *
   * @throws std::invalid_argument - If confidence_scaler is not finite or <= 0.
   */
  explicit bollinger_analyzer(options opts = {});

  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  options _options;
};

} // namespace howling
