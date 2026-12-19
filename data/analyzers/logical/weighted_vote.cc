#include "data/analyzers/logical/weighted_vote.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

void validate_threshold(double threshold, std::string_view name) {
  if (!std::isfinite(threshold) || threshold < 0.0 || threshold > 1.0) {
    throw std::invalid_argument(
        std::format("{} must be finite and in [0.0, 1.0].", name));
  }
}

double clamp_confidence(double confidence) {
  if (!std::isfinite(confidence)) return 0.0;
  return std::clamp(confidence, 0.0, 1.0);
}

} // namespace

weighted_vote_analyzer::weighted_vote_analyzer(
    std::vector<weighted_vote_entry> entries, options opts)
    : _entries(std::move(entries)), _options(opts) {
  if (_entries.empty()) {
    throw std::invalid_argument(
        "WeightedVote requires at least one child entry.");
  }
  validate_threshold(_options.buy_threshold, "WeightedVote buy_threshold");
  validate_threshold(_options.sell_threshold, "WeightedVote sell_threshold");

  for (const weighted_vote_entry& entry : _entries) {
    if (!entry.child) {
      throw std::invalid_argument(
          "WeightedVote entry child analyzer must not be null.");
    }
    if (!std::isfinite(entry.weight) || entry.weight <= 0.0) {
      throw std::invalid_argument(
          "WeightedVote entry weight must be finite and positive.");
    }
    _total_weight += entry.weight;
  }
  if (!std::isfinite(_total_weight) || _total_weight <= 0.0) {
    throw std::invalid_argument(
        "WeightedVote total weight must be finite and positive.");
  }
}

decision weighted_vote_analyzer::analyze(
    stock::Symbol symbol, const trading_state& data) {
  double directional_sum = 0.0;
  double hold_sum = 0.0;

  for (const weighted_vote_entry& entry : _entries) {
    const decision child_decision = entry.child->analyze(symbol, data);
    const double confidence = clamp_confidence(child_decision.confidence);
    switch (child_decision.act) {
      case action::BUY:
        directional_sum += entry.weight * confidence;
        break;
      case action::SELL:
        directional_sum -= entry.weight * confidence;
        break;
      case action::HOLD:
        hold_sum += entry.weight * confidence;
        break;
      case action::NO_ACTION:
        break;
    }
  }

  double normalized = directional_sum / _total_weight;
  if (_options.hold_dampens) {
    const double hold_factor =
        std::clamp(1.0 - (hold_sum / _total_weight), 0.0, 1.0);
    normalized *= hold_factor;
  }

  if (normalized > 0.0 && normalized >= _options.buy_threshold) {
    return {.act = action::BUY, .confidence = std::clamp(normalized, 0.0, 1.0)};
  }
  if (normalized < 0.0 && -normalized >= _options.sell_threshold) {
    return {
        .act = action::SELL, .confidence = std::clamp(-normalized, 0.0, 1.0)};
  }
  return NO_ACTION;
}

} // namespace howling::logical
