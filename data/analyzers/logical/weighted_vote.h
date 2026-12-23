#pragma once

#include <memory>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Weighted child entry participating in a weighted-vote ensemble.
 */
struct weighted_vote_entry {
  // Child analyzer contributing a directional or hold decision.
  std::unique_ptr<howling::analyzer> child;
  // Positive finite weight applied to this child's confidence.
  double weight = 1.0;
};

/**
 * @brief Threshold and dampening options for weighted-vote aggregation.
 */
struct weighted_vote_options {
  // Minimum positive normalized score required to emit BUY.
  double buy_threshold = 0.5;
  // Minimum negative normalized score magnitude required to emit SELL.
  double sell_threshold = 0.5;
  // When true, HOLD decisions dampen the net normalized score proportionally.
  bool hold_dampens = false;
};

/**
 * @brief Blends weighted child analyzer decisions into a single directional
 *  signal.
 *
 * Evaluates all child entries on every bar, accumulates confidence-weighted
 * BUY (+1) and SELL (-1) votes normalized by total weight, optionally dampens
 * the score using weighted HOLD confidences, and emits BUY or SELL when the
 * respective threshold is met.
 *
 * Thread-compatible: delegates to child analyzers which may maintain
 * per-symbol state.
 */
class weighted_vote_analyzer : public analyzer {
public:
  using entry = weighted_vote_entry;
  using options = weighted_vote_options;

  /**
   * @brief Constructs a weighted-vote analyzer from entries and options.
   *
   * @param entries Non-empty list of weighted child analyzers.
   * @param opts    Threshold and hold-dampening configuration.
   *
   * @throws std::invalid_argument - If @p entries is empty, any child is null,
   *  any weight is non-finite or non-positive, the total weight overflows to
   *  infinity, or either threshold is outside [0.0, 1.0] or non-finite.
   */
  explicit weighted_vote_analyzer(
      std::vector<weighted_vote_entry> entries, options opts = {});

  /**
   * @brief Evaluates all weighted entries and returns the blended decision.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return BUY, SELL, or NO_ACTION based on normalized weighted score.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::vector<weighted_vote_entry> _entries;
  options _options;
  double _total_weight = 0.0;
};

} // namespace howling::logical
