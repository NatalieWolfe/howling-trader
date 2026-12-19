#pragma once

#include <memory>
#include <unordered_map>

#include "containers/circular_buffer.h"
#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Aggregation strategy across a rolling per-symbol decision window.
 */
enum class window_mode {
  // Emit the active action with strictly greatest mean confidence.
  TOP_MEAN_CONFIDENCE,
  // Emit an active action when its count strictly exceeds half the window.
  MAJORITY_VOTE,
  // Emit an active action only when every buffered entry agrees.
  ALL_AGREE,
  // Emit an active action when the trailing minimum_samples entries agree.
  CONSECUTIVE,
};

/**
 * @brief Configuration options for `window_analyzer`.
 */
struct window_options {
  // Rolling window capacity in bars (1 to 10000).
  int size = 1;
  // Minimum buffered samples before emitting; 0 defaults to `size`.
  int minimum_samples = 0;
  // Aggregation strategy across buffered decisions.
  window_mode mode = window_mode::TOP_MEAN_CONFIDENCE;
};

/**
 * @brief Aggregates a child analyzer's decisions over a per-symbol rolling
 * window.
 *
 * Thread-compatible: external synchronization is required for concurrent access
 * across `analyze()` calls.
 */
class window_analyzer : public analyzer {
public:
  using mode = window_mode;
  using options = window_options;

  /**
   * @brief Constructs a rolling-window analyzer wrapping @p child.
   *
   * @param child Child analyzer evaluated on every bar.
   * @param opts  Window capacity, minimum warmup samples, and aggregation mode.
   *
   * @throws std::invalid_argument - When @p child is null, @p opts.size is
   *  outside `[1, 10000]`, @p opts.minimum_samples is outside `[1, size]` (when
   *  non-zero), or @p opts.mode is invalid.
   */
  explicit window_analyzer(std::unique_ptr<analyzer> child, options opts = {});

  /**
   * @brief Evaluates the child analyzer, records its decision for @p symbol,
   * and aggregates the symbol's rolling buffer.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return Aggregated decision once `minimum_samples` are buffered, or
   *  `NO_ACTION` during warmup or when no aggregation rule matches.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  decision _evaluate_window(const circular_buffer<decision>& buffer) const;
  decision
  _evaluate_top_mean_confidence(const circular_buffer<decision>& buffer) const;
  decision
  _evaluate_majority_vote(const circular_buffer<decision>& buffer) const;
  decision _evaluate_all_agree(const circular_buffer<decision>& buffer) const;
  decision _evaluate_consecutive(const circular_buffer<decision>& buffer) const;

  std::unique_ptr<analyzer> _child;
  options _options;
  std::unordered_map<stock::Symbol, circular_buffer<decision>> _buffers;
};

} // namespace howling::logical
