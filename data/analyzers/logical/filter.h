#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Configuration options for `filter_analyzer`.
 */
struct filter_options {
  // Permitted child actions; empty allows all actions.
  std::vector<action> allow_actions;
  // Minimum confidence required for the child decision to pass.
  std::optional<double> minimum_confidence;
  // If true, requires strict inequality (`>`) instead of `>=`.
  bool minimum_exclusive = false;
  // Multiplier applied to passing confidence, clamped to `[0.0, 1.0]`.
  std::optional<double> confidence_scale;
  // Action emitted with `0.0` confidence when a decision is filtered out.
  action fallback_action = action::NO_ACTION;
};

/**
 * @brief Filters and scales decisions emitted by a child analyzer.
 *
 * Always evaluates the child analyzer once per `analyze()` call so stateful
 * children remain synchronized with every bar.
 *
 * Thread-compatible: external synchronization is required if the child analyzer
 * is stateful.
 */
class filter_analyzer : public analyzer {
public:
  using options = filter_options;

  /**
   * @brief Constructs a filter analyzer wrapping @p child.
   *
   * @param child Child analyzer whose decisions are filtered or scaled.
   * @param opts  Filter thresholds, action allow-list, scaling, and fallback.
   *
   * @throws std::invalid_argument - When @p child is null,
   *  @p opts.minimum_confidence is outside `[0.0, 1.0]` or non-finite,
   *  @p opts.confidence_scale is non-positive or non-finite, or an action enum
   *  value is invalid.
   */
  explicit filter_analyzer(std::unique_ptr<analyzer> child, options opts = {});

  /**
   * @brief Evaluates the child analyzer and applies action, confidence, and
   * scaling rules.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return Filtered/scaled child decision, or `{fallback_action, 0.0}` when
   *  rejected.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::unique_ptr<analyzer> _child;
  options _options;
};

} // namespace howling::logical
