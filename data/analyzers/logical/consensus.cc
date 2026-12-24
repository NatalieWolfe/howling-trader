#include "data/analyzers/logical/consensus.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzers/logical/logical_utils.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

struct vote_tally {
  action act = action::NO_ACTION;
  int count = 0;
  double sum_confidence = 0.0;
  double min_confidence = std::numeric_limits<double>::max();
  double max_confidence = std::numeric_limits<double>::lowest();

  void record(double confidence) {
    const double safe_confidence = std::isfinite(confidence) ? confidence : 0.0;
    ++count;
    sum_confidence += safe_confidence;
    min_confidence = std::min(min_confidence, safe_confidence);
    max_confidence = std::max(max_confidence, safe_confidence);
  }
};

double
aggregate_confidence(const vote_tally& winner, aggregation_method aggregation) {
  double raw_confidence = 0.0;
  switch (aggregation) {
    case aggregation_method::MINIMUM:
      raw_confidence = winner.min_confidence;
      break;
    case aggregation_method::MEAN:
      raw_confidence =
          winner.sum_confidence / static_cast<double>(winner.count);
      break;
    case aggregation_method::MAXIMUM:
      raw_confidence = winner.max_confidence;
      break;
  }
  return clamp_confidence(raw_confidence);
}

} // namespace

consensus_analyzer::consensus_analyzer(
    std::vector<std::unique_ptr<analyzer>> children, options opts)
    : _children(std::move(children)), _options(opts) {
  if (_children.empty()) {
    throw std::invalid_argument(
        "Consensus analyzer requires at least one child analyzer.");
  }
  for (const std::unique_ptr<analyzer>& child : _children) {
    if (!child) {
      throw std::invalid_argument(
          "Consensus analyzer children must not be null.");
    }
  }
  if (_options.minimum_agreement == 0) {
    _options.minimum_agreement = static_cast<int>(_children.size());
  }
  if (_options.minimum_agreement < 1 ||
      _options.minimum_agreement > static_cast<int>(_children.size())) {
    throw std::invalid_argument(
        "Consensus minimum_agreement must be in [1, children.size()].");
  }
  switch (_options.aggregation) {
    case aggregation_method::MINIMUM:
    case aggregation_method::MEAN:
    case aggregation_method::MAXIMUM:
      break;
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown consensus confidence_aggregation: {}.",
              static_cast<int>(_options.aggregation)));
  }
}

decision
consensus_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  std::array<vote_tally, 3> tallies = {{
      {.act = action::HOLD},
      {.act = action::BUY},
      {.act = action::SELL},
  }};

  bool hold_veto = false;
  // Evaluate all children every bar so stateful analyzers stay warm.
  for (const std::unique_ptr<analyzer>& child : _children) {
    const decision child_decision = child->analyze(symbol, data);
    if (child_decision.act == action::NO_ACTION) continue;
    if (child_decision.act == action::HOLD && _options.obey_hold) {
      hold_veto = true;
      continue;
    }
    const std::optional<std::size_t> action_index =
        active_action_index(child_decision.act);
    if (!action_index.has_value()) {
      throw std::invalid_argument(
          std::format(
              "Invalid consensus action: {}.",
              static_cast<int>(child_decision.act)));
    }
    tallies[*action_index].record(child_decision.confidence);
  }

  if (hold_veto) return NO_ACTION;

  int max_count = 0;
  for (const vote_tally& tally : tallies) {
    max_count = std::max(max_count, tally.count);
  }
  if (max_count < _options.minimum_agreement) return NO_ACTION;

  const vote_tally* winner = nullptr;
  int winner_count = 0;
  for (const vote_tally& tally : tallies) {
    if (tally.count == max_count) {
      winner = &tally;
      ++winner_count;
    }
  }
  if (winner_count != 1 || winner == nullptr) return NO_ACTION;

  return {
      .act = winner->act,
      .confidence = aggregate_confidence(*winner, _options.aggregation),
  };
}

} // namespace howling::logical
