#include "data/analyzers/logical/common.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "data/analyzer.h"

namespace howling::logical {

bool is_valid_action(action act) {
  switch (act) {
    case action::NO_ACTION:
    case action::HOLD:
    case action::BUY:
    case action::SELL:
      return true;
  }
  return false;
}

void validate_action(action act, std::string_view context) {
  if (!is_valid_action(act)) {
    throw std::invalid_argument(
        std::format(
            "{} action is invalid: {}.", context, static_cast<int>(act)));
  }
}

std::optional<std::size_t> active_action_index(action act) {
  switch (act) {
    case action::HOLD:
      return 0;
    case action::BUY:
      return 1;
    case action::SELL:
      return 2;
    case action::NO_ACTION:
      return std::nullopt;
  }
  return std::nullopt;
}

bool is_valid_confidence(double confidence) {
  return std::isfinite(confidence) && confidence >= 0.0 && confidence <= 1.0;
}

void validate_confidence(double value, std::string_view field_name) {
  if (!is_valid_confidence(value)) {
    throw std::invalid_argument(
        std::format("{} must be finite and in [0.0, 1.0].", field_name));
  }
}

double clamp_confidence(double confidence) {
  if (!std::isfinite(confidence)) return 0.0;
  return std::clamp(confidence, 0.0, 1.0);
}

} // namespace howling::logical
