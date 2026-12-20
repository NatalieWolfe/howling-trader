#include "data/analyzers/logical/gate.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

void validate_taper_mode(gate_taper_mode mode) {
  switch (mode) {
    case gate_taper_mode::NO_TAPER:
    case gate_taper_mode::LINEAR_THRESHOLD:
    case gate_taper_mode::MULTIPLICATIVE:
      return;
  }
  throw std::invalid_argument(
      std::format("Unknown gate taper_mode: {}.", static_cast<int>(mode)));
}

void validate_action(action act) {
  switch (act) {
    case action::NO_ACTION:
    case action::HOLD:
    case action::BUY:
    case action::SELL:
      return;
  }
  throw std::invalid_argument(
      std::format("Unknown gate action: {}.", static_cast<int>(act)));
}

} // namespace

gate_analyzer::gate_analyzer(
    std::unique_ptr<analyzer> gate,
    std::unique_ptr<analyzer> target,
    options opts)
    : _gate(std::move(gate)), _target(std::move(target)),
      _options(std::move(opts)) {
  if (!_gate) {
    throw std::invalid_argument("Gate analyzer must not be null.");
  }
  if (!_target) {
    throw std::invalid_argument("Target analyzer must not be null.");
  }
  if (!std::isfinite(_options.block_threshold) ||
      _options.block_threshold < 0.0 || _options.block_threshold > 1.0) {
    throw std::invalid_argument(
        "Gate block_threshold must be finite and in [0.0, 1.0].");
  }
  validate_taper_mode(_options.taper_mode);
  if (_options.gated_actions.empty()) {
    _options.gated_actions = {action::BUY, action::SELL};
  }
  for (action act : _options.gated_actions) validate_action(act);
}

decision
gate_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  // Always evaluate both children every bar so stateful analyzers stay warm.
  const decision gate_decision = _gate->analyze(symbol, data);
  const decision target_decision = _target->analyze(symbol, data);

  if (_options.passthrough_gate_sell && gate_decision.act == action::SELL) {
    return std::isfinite(gate_decision.confidence) ? gate_decision : NO_ACTION;
  }
  if (!_is_gated(target_decision.act)) {
    return std::isfinite(target_decision.confidence) ? target_decision
                                                     : NO_ACTION;
  }
  if (!std::isfinite(target_decision.confidence)) return NO_ACTION;
  if (gate_decision.act != action::HOLD) return target_decision;
  if (!std::isfinite(gate_decision.confidence)) return NO_ACTION;

  const double target_confidence =
      std::clamp(target_decision.confidence, 0.0, 1.0);
  const double gate_confidence = std::clamp(gate_decision.confidence, 0.0, 1.0);

  switch (_options.taper_mode) {
    case gate_taper_mode::NO_TAPER: {
      if (gate_confidence >= _options.block_threshold) return NO_ACTION;
      return target_decision;
    }
    case gate_taper_mode::LINEAR_THRESHOLD: {
      if (gate_confidence >= 1.0 || target_confidence <= gate_confidence) {
        return NO_ACTION;
      }
      const double scaled = std::clamp(
          (target_confidence - gate_confidence) / (1.0 - gate_confidence),
          0.0,
          1.0);
      return {.act = target_decision.act, .confidence = scaled};
    }
    case gate_taper_mode::MULTIPLICATIVE: {
      const double scaled = target_confidence * (1.0 - gate_confidence);
      if (scaled <= 0.0) return NO_ACTION;
      return {
          .act = target_decision.act,
          .confidence = std::clamp(scaled, 0.0, 1.0),
      };
    }
  }
  return NO_ACTION;
}

bool gate_analyzer::_is_gated(action target_action) const {
  return std::ranges::contains(_options.gated_actions, target_action);
}

} // namespace howling::logical
