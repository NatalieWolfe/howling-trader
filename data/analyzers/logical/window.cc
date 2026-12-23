#include "data/analyzers/logical/window.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

#include "containers/circular_buffer.h"
#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

constexpr int MAX_WINDOW_SIZE = 10'000;

constexpr std::array<action, 3> ACTIVE_ACTIONS = {
    action::HOLD, action::BUY, action::SELL};

int active_action_index(action act) {
  switch (act) {
    case action::HOLD:
      return 0;
    case action::BUY:
      return 1;
    case action::SELL:
      return 2;
    case action::NO_ACTION:
      return -1;
  }
  return -1;
}

bool is_valid_mode(window_mode mode_value) {
  switch (mode_value) {
    case window_mode::TOP_MEAN_CONFIDENCE:
    case window_mode::MAJORITY_VOTE:
    case window_mode::ALL_AGREE:
    case window_mode::CONSECUTIVE:
      return true;
  }
  return false;
}

bool is_valid_confidence(double confidence) {
  return std::isfinite(confidence) && confidence >= 0.0 && confidence <= 1.0;
}

struct action_stats {
  std::array<std::size_t, 3> action_counts = {0, 0, 0};
  std::array<double, 3> confidence_sums = {0.0, 0.0, 0.0};
};

std::optional<action_stats>
accumulate_decisions(const circular_buffer<decision>& buffer) {
  // Accumulate decisions.
  action_stats stats;
  for (const decision entry : buffer) {
    const int action_index = active_action_index(entry.act);
    if (action_index < 0) continue;
    if (!is_valid_confidence(entry.confidence)) return std::nullopt;
    ++stats.action_counts[static_cast<std::size_t>(action_index)];
    stats.confidence_sums[static_cast<std::size_t>(action_index)] +=
        entry.confidence;
  }
  return stats;
}

std::optional<double>
mean_confidence(double confidence_sum, std::size_t count) {
  if (count == 0) return std::nullopt;
  const double mean = confidence_sum / static_cast<double>(count);
  if (!is_valid_confidence(mean)) return std::nullopt;
  return mean;
}

decision
mean_action_confidence(action act, double confidence_sum, std::size_t count) {
  const std::optional<double> mean = mean_confidence(confidence_sum, count);
  if (!mean.has_value()) return NO_ACTION;
  return {.act = act, .confidence = *mean};
}

} // namespace

window_analyzer::window_analyzer(std::unique_ptr<analyzer> child, options opts)
    : _child(std::move(child)), _options(opts) {
  if (!_child) {
    throw std::invalid_argument("Window child analyzer must not be null.");
  }
  if (_options.size < 1 || _options.size > MAX_WINDOW_SIZE) {
    throw std::invalid_argument(
        std::format("Window size must be in [1, {}].", MAX_WINDOW_SIZE));
  }
  if (_options.minimum_samples == 0) {
    _options.minimum_samples = _options.size;
  } else if (
      _options.minimum_samples < 1 ||
      _options.minimum_samples > _options.size) {
    throw std::invalid_argument("Window minimum_samples must be in [1, size].");
  }
  if (!is_valid_mode(_options.mode)) {
    throw std::invalid_argument("Window mode is invalid.");
  }
}

decision
window_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  const decision current = _child->analyze(symbol, data);
  circular_buffer<decision>& buffer =
      _buffers.try_emplace(symbol, static_cast<uint32_t>(_options.size))
          .first->second;
  buffer.push_back(current);

  if (buffer.size() < static_cast<std::size_t>(_options.minimum_samples)) {
    return NO_ACTION;
  }
  return _evaluate_window(buffer);
}

decision window_analyzer::_evaluate_window(
    const circular_buffer<decision>& buffer) const {
  switch (_options.mode) {
    case window_mode::TOP_MEAN_CONFIDENCE:
      return _evaluate_top_mean_confidence(buffer);
    case window_mode::MAJORITY_VOTE:
      return _evaluate_majority_vote(buffer);
    case window_mode::ALL_AGREE:
      return _evaluate_all_agree(buffer);
    case window_mode::CONSECUTIVE:
      return _evaluate_consecutive(buffer);
  }
  return NO_ACTION;
}

decision window_analyzer::_evaluate_top_mean_confidence(
    const circular_buffer<decision>& buffer) const {
  const std::optional<action_stats> stats = accumulate_decisions(buffer);
  if (!stats.has_value()) return NO_ACTION;

  bool tied = false;
  action best_action = action::NO_ACTION;
  std::optional<double> best_mean;

  for (std::size_t i = 0; i < ACTIVE_ACTIONS.size(); ++i) {
    if (stats->action_counts[i] == 0) continue;
    const std::optional<double> mean =
        mean_confidence(stats->confidence_sums[i], stats->action_counts[i]);
    if (!mean.has_value()) return NO_ACTION;
    if (!best_mean.has_value() || *mean > *best_mean) {
      tied = false;
      best_action = ACTIVE_ACTIONS[i];
      best_mean = *mean;
    } else if (*mean == *best_mean) {
      tied = true;
    }
  }

  if (!best_mean.has_value() || tied) return NO_ACTION;
  return {.act = best_action, .confidence = *best_mean};
}

decision window_analyzer::_evaluate_majority_vote(
    const circular_buffer<decision>& buffer) const {
  const std::optional<action_stats> stats = accumulate_decisions(buffer);
  if (!stats.has_value()) return NO_ACTION;

  const std::size_t total = buffer.size();
  for (std::size_t i = 0; i < ACTIVE_ACTIONS.size(); ++i) {
    if (stats->action_counts[i] * 2 > total) {
      return mean_action_confidence(
          ACTIVE_ACTIONS[i],
          stats->confidence_sums[i],
          stats->action_counts[i]);
    }
  }
  return NO_ACTION;
}

decision window_analyzer::_evaluate_all_agree(
    const circular_buffer<decision>& buffer) const {
  const std::size_t total = buffer.size();
  const action target_action = buffer[0].act;
  if (target_action == action::NO_ACTION) return NO_ACTION;

  double confidence_sum = 0.0;
  for (std::size_t i = 0; i < total; ++i) {
    const decision entry = buffer[static_cast<uint32_t>(i)];
    if (entry.act != target_action || !is_valid_confidence(entry.confidence)) {
      return NO_ACTION;
    }
    confidence_sum += entry.confidence;
  }

  return mean_action_confidence(target_action, confidence_sum, total);
}

decision window_analyzer::_evaluate_consecutive(
    const circular_buffer<decision>& buffer) const {
  const std::size_t required =
      static_cast<std::size_t>(_options.minimum_samples);
  const std::size_t total = buffer.size();
  const std::size_t start = total - required;
  const action target_action = buffer[static_cast<uint32_t>(start)].act;
  if (target_action == action::NO_ACTION) return NO_ACTION;

  double confidence_sum = 0.0;
  for (std::size_t i = start; i < total; ++i) {
    const decision entry = buffer[static_cast<uint32_t>(i)];
    if (entry.act != target_action || !is_valid_confidence(entry.confidence)) {
      return NO_ACTION;
    }
    confidence_sum += entry.confidence;
  }

  return mean_action_confidence(target_action, confidence_sum, required);
}

} // namespace howling::logical
