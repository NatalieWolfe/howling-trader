#include "data/analyzers/logical/filter.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

#include "data/analyzer.h"
#include "data/analyzers/logical/logical_utils.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

filter_analyzer::filter_analyzer(std::unique_ptr<analyzer> child, options opts)
    : _child(std::move(child)), _options(std::move(opts)) {
  if (!_child) {
    throw std::invalid_argument("Filter child analyzer must not be null.");
  }
  for (action allowed : _options.allow_actions) {
    validate_action(allowed, "Filter allow_actions");
  }
  if (_options.minimum_confidence.has_value()) {
    validate_confidence(
        *_options.minimum_confidence, "Filter minimum_confidence");
  }
  if (_options.confidence_scale.has_value()) {
    const double scale = *_options.confidence_scale;
    if (!std::isfinite(scale) || scale <= 0.0) {
      throw std::invalid_argument(
          "Filter confidence_scale must be finite and positive.");
    }
  }
  validate_action(_options.fallback_action, "Filter fallback_action");
}

decision
filter_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  const decision child_decision = _child->analyze(symbol, data);
  const decision fallback{.act = _options.fallback_action, .confidence = 0.0};

  if (!std::isfinite(child_decision.confidence)) return fallback;

  if (!_options.allow_actions.empty() &&
      std::ranges::find(_options.allow_actions, child_decision.act) ==
          _options.allow_actions.end()) {
    return fallback;
  }

  if (_options.minimum_confidence.has_value()) {
    const double minimum = *_options.minimum_confidence;
    const bool passes = _options.minimum_exclusive
        ? child_decision.confidence > minimum
        : child_decision.confidence >= minimum;
    if (!passes) return fallback;
  }

  double confidence = child_decision.confidence;
  if (_options.confidence_scale.has_value()) {
    confidence = std::clamp(confidence * *_options.confidence_scale, 0.0, 1.0);
  }
  return {.act = child_decision.act, .confidence = confidence};
}

} // namespace howling::logical
