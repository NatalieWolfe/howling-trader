#pragma once

#include <memory>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Confidence tapering strategy when the gate analyzer emits HOLD.
 */
enum class gate_taper_mode {
  // Hard-blocks target decisions once gate HOLD confidence reaches
  // block_threshold.
  NO_TAPER,
  // Linearly rescales target confidence above gate HOLD confidence.
  LINEAR_THRESHOLD,
  // Scales target confidence multiplicatively by (1.0 - gate confidence).
  MULTIPLICATIVE,
};

/**
 * @brief Configuration options for `gate_analyzer`.
 */
struct gate_options {
  // Target actions subject to gating. Defaults to {BUY, SELL}.
  std::vector<action> gated_actions = {action::BUY, action::SELL};
  // How a HOLD decision from the gate analyzer scales or blocks target.
  gate_taper_mode taper_mode = gate_taper_mode::NO_TAPER;
  // Minimum gate HOLD confidence required to block in NO_TAPER mode, in
  // [0.0, 1.0].
  double block_threshold = 0.5;
  // If true, a SELL decision from gate overrides target immediately.
  bool passthrough_gate_sell = false;
};

/**
 * @brief Logical analyzer that gates or tapers a target analyzer using a
 * separate gate/veto analyzer.
 *
 * Evaluates both `gate` and `target` on every bar so stateful child analyzers
 * stay warm even when a passthrough or veto occurs.
 *
 * Thread-compatible: external synchronization is required if child analyzers
 * are stateful.
 */
class gate_analyzer : public analyzer {
public:
  using options = gate_options;
  using taper_mode = gate_taper_mode;

  /**
   * @brief Constructs a gate analyzer wrapping @p gate and @p target.
   *
   * @param gate   Analyzer acting as the gate/veto signal.
   * @param target Target analyzer whose decisions are gated or tapered.
   * @param opts   Gating, tapering, and passthrough configuration.
   *
   * @throws std::invalid_argument - When @p gate or @p target is null,
   *  `block_threshold` is not finite or outside [0.0, 1.0], `taper_mode` is
   *  unknown, or `gated_actions` contains an unknown action value.
   */
  gate_analyzer(
      std::unique_ptr<analyzer> gate,
      std::unique_ptr<analyzer> target,
      options opts = {});

  /**
   * @brief Evaluates @p gate and @p target and applies gating/tapering rules.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return Resulting gated, tapered, or passed-through decision.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  [[nodiscard]] bool _is_gated(action target_action) const;

  std::unique_ptr<analyzer> _gate;
  std::unique_ptr<analyzer> _target;
  options _options;
};

} // namespace howling::logical
