#include "data/analyzers/logical/window.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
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
  std::array<std::size_t, 3> counts = {0, 0, 0};
  std::array<double, 3> confidence_sums = {0.0, 0.0, 0.0};

  for (const decision entry : buffer) {
    const int index = active_action_index(entry.act);
    if (index < 0) continue;
    ++counts[static_cast<std::size_t>(index)];
    confidence_sums[static_cast<std::size_t>(index)] += entry.confidence;
  }

  bool has_best = false;
  bool tied = false;
  action best_action = action::NO_ACTION;
  double best_mean = 0.0;

  for (std::size_t i = 0; i < ACTIVE_ACTIONS.size(); ++i) {
    if (counts[i] == 0) continue;
    const double mean = confidence_sums[i] / static_cast<double>(counts[i]);
    if (!std::isfinite(mean)) return NO_ACTION;
    if (!has_best || mean > best_mean) {
      has_best = true;
      tied = false;
      best_action = ACTIVE_ACTIONS[i];
      best_mean = mean;
    } else if (mean == best_mean) {
      tied = true;
    }
  }

  if (!has_best || tied) return NO_ACTION;
  return {.act = best_action, .confidence = best_mean};
}

decision window_analyzer::_evaluate_majority_vote(
    const circular_buffer<decision>& buffer) const {
  std::array<std::size_t, 3> counts = {0, 0, 0};
  std::array<double, 3> confidence_sums = {0.0, 0.0, 0.0};

  for (const decision entry : buffer) {
    const int index = active_action_index(entry.act);
    if (index < 0) continue;
    ++counts[static_cast<std::size_t>(index)];
    confidence_sums[static_cast<std::size_t>(index)] += entry.confidence;
  }

  const std::size_t total = buffer.size();
  for (std::size_t i = 0; i < ACTIVE_ACTIONS.size(); ++i) {
    if (counts[i] * 2 > total) {
      const double mean = confidence_sums[i] / static_cast<double>(counts[i]);
      if (!std::isfinite(mean)) return NO_ACTION;
      return {.act = ACTIVE_ACTIONS[i], .confidence = mean};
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
    if (entry.act != target_action) return NO_ACTION;
    confidence_sum += entry.confidence;
  }

  const double mean = confidence_sum / static_cast<double>(total);
  if (!std::isfinite(mean)) return NO_ACTION;
  return {.act = target_action, .confidence = mean};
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
    if (entry.act != target_action) return NO_ACTION;
    confidence_sum += entry.confidence;
  }

  const double mean = confidence_sum / static_cast<double>(required);
  if (!std::isfinite(mean)) return NO_ACTION;
  return {.act = target_action, .confidence = mean};
}

} // namespace howling::logical
