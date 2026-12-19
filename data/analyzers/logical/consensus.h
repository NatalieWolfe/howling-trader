#pragma once

#include <memory>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Strategy for combining numeric values across agreeing child votes.
 */
enum class aggregation_method {
  MINIMUM,
  MEAN,
  MAXIMUM,
};

/**
 * @brief Configuration options for `consensus_analyzer`.
 */
struct consensus_options {
  // Minimum agreeing children required to emit a decision. Zero defaults to
  // all children.
  int minimum_agreement = 0;
  // Strategy used to aggregate confidences of the winning action.
  aggregation_method aggregation = aggregation_method::MEAN;
  // If true, any child HOLD decision vetoes BUY/SELL and yields NO_ACTION.
  bool obey_hold = false;
};

/**
 * @brief Combinator analyzer that aggregates votes across all child analyzers.
 *
 * Always evaluates every child analyzer on each bar so stateful children remain
 * warm. Active actions (`BUY`, `SELL`, and `HOLD` when `obey_hold` is false)
 * compete by vote count; `NO_ACTION` never votes. Emits the winning action when
 * a single active action holds a strict plurality meeting `minimum_agreement`
 * (and is not vetoed by `HOLD` when `obey_hold` is true).
 *
 * Thread-compatible: external synchronization is required for concurrent
 * access.
 */
class consensus_analyzer : public analyzer {
public:
  using aggregation = aggregation_method;
  using options = consensus_options;

  /**
   * @brief Constructs a consensus analyzer from child analyzers and options.
   *
   * @param children
   *  Child analyzers voting on each bar.
   * @param opts
   *  Consensus voting, HOLD veto, and confidence aggregation options.
   *
   * @throws std::invalid_argument - When @p children is empty or contains a
   * null entry, `minimum_agreement` is outside `[1, children.size()]`
   * (excluding 0 which defaults to `children.size()`), or `aggregation` is
   * invalid.
   */
  explicit consensus_analyzer(
      std::vector<std::unique_ptr<analyzer>> children, options opts = {});

  /**
   * @brief Evaluates all children and returns the consensus decision.
   *
   * @param symbol Stock symbol to analyze.
   * @param data   Current trading state.
   *
   * @return Winning consensus decision with aggregated confidence clamped to
   *  `[0.0, 1.0]`, or NO_ACTION on veto, tie, or insufficient agreement.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::vector<std::unique_ptr<analyzer>> _children;
  options _options;
};

} // namespace howling::logical
