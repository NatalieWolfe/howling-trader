#pragma once

#include "containers/vector.h"
#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling {

/**
 * @brief Configuration parameters for the MACD crossover analyzer.
 */
struct macd_options {
  // Multiplier applied to crossover slope when computing confidence.
  double crossover_scaler = 5.0;
};

/**
 * @brief Looks for the crossover points in the MACD momentum trend.
 *
 * Thread-safe: holds only immutable configuration and no mutable state.
 */
class macd_crossover_analyzer : public analyzer {
public:
  using options = macd_options;

  /**
   * @brief Constructs a MACD crossover analyzer using the CLI flag default for
   * crossover_scaler.
   *
   * @param period Member pointer selecting the aggregation series to analyze.
   *
   * @throws std::invalid_argument - If period is null or the flag scaler is
   *  not finite and positive.
   */
  explicit macd_crossover_analyzer(
      vector<window> aggregations::* period = &aggregations::one_minute);

  /**
   * @brief Constructs a MACD crossover analyzer with explicit options.
   *
   * @param period Member pointer selecting the aggregation series to analyze.
   * @param opts   MACD crossover configuration.
   *
   * @throws std::invalid_argument - If period is null or crossover_scaler is
   *  not finite and positive.
   */
  macd_crossover_analyzer(vector<window> aggregations::* period, options opts);

  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  vector<window> aggregations::* _period;
  options _options;
};

} // namespace howling
