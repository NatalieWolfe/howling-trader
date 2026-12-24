#include "data/analyzers/logical/condition.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/logical_utils.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

void validate_action(action act) {
  switch (act) {
    case action::NO_ACTION:
    case action::HOLD:
    case action::BUY:
    case action::SELL:
      return;
  }
  throw std::invalid_argument(
      std::format(
          "DecisionMatch action is invalid: {}.", static_cast<int>(act)));
}

void validate_confidence_bound(double value, std::string_view field_name) {
  if (!std::isfinite(value) || value < 0.0 || value > 1.0) {
    throw std::invalid_argument(
        std::format("{} must be finite and in [0.0, 1.0].", field_name));
  }
}

void validate_condition_list(
    const std::vector<std::unique_ptr<condition>>& conditions,
    std::string_view combinator_name) {
  if (conditions.empty()) {
    throw std::invalid_argument(
        std::format(
            "{} condition requires at least one child condition.",
            combinator_name));
  }
  for (const std::unique_ptr<condition>& child : conditions) {
    if (!child) {
      throw std::invalid_argument(
          std::format(
              "{} condition must not contain null children.", combinator_name));
    }
  }
}

std::vector<std::unique_ptr<condition>> build_condition_group(
    const Analyzer::Logical::Condition::Group& group,
    const std::function<std::unique_ptr<analyzer>(const Analyzer&)>& load_child,
    std::string_view combinator_name) {
  if (group.conditions().empty()) {
    throw std::invalid_argument(
        std::format(
            "Condition {} requires at least one child condition.",
            combinator_name));
  }
  std::vector<std::unique_ptr<condition>> children;
  children.reserve(static_cast<std::size_t>(group.conditions_size()));
  for (const Analyzer::Logical::Condition& child : group.conditions()) {
    children.push_back(build_condition(child, load_child));
  }
  return children;
}

} // namespace

decision_match_condition::decision_match_condition(
    std::unique_ptr<analyzer> source, decision_match_options options)
    : _source(std::move(source)), _options(std::move(options)) {
  if (!_source) {
    throw std::invalid_argument(
        "DecisionMatch condition requires a non-null source analyzer.");
  }
  for (action allowed : _options.actions) validate_action(allowed);
  if (_options.minimum_confidence.has_value()) {
    validate_confidence_bound(
        *_options.minimum_confidence, "DecisionMatch minimum_confidence");
  }
  if (_options.maximum_confidence.has_value()) {
    validate_confidence_bound(
        *_options.maximum_confidence, "DecisionMatch maximum_confidence");
  }
  if (_options.minimum_confidence.has_value() &&
      _options.maximum_confidence.has_value()) {
    const bool valid_bounds = _options.minimum_exclusive
        ? *_options.minimum_confidence < *_options.maximum_confidence
        : *_options.minimum_confidence <= *_options.maximum_confidence;
    if (!valid_bounds) {
      throw std::invalid_argument(
          "DecisionMatch minimum_confidence must not exceed "
          "maximum_confidence.");
    }
  }
}

bool decision_match_condition::evaluate(
    stock::Symbol symbol, const trading_state& data) const {
  const decision result = _source->analyze(symbol, data);
  if (!_options.actions.empty() &&
      std::ranges::find(_options.actions, result.act) ==
          _options.actions.end()) {
    return false;
  }
  if (_options.minimum_confidence.has_value()) {
    const double minimum = *_options.minimum_confidence;
    const bool passes_minimum = _options.minimum_exclusive
        ? result.confidence > minimum
        : result.confidence >= minimum;
    if (!passes_minimum) return false;
  }
  if (_options.maximum_confidence.has_value() &&
      !(result.confidence <= *_options.maximum_confidence)) {
    return false;
  }
  return true;
}

state_predicate_condition::state_predicate_condition(
    Analyzer::Logical::Condition::StatePredicate predicate)
    : _predicate(predicate) {
  switch (_predicate) {
    case Analyzer::Logical::Condition::CAN_BUY:
    case Analyzer::Logical::Condition::CAN_SELL:
    case Analyzer::Logical::Condition::MARKET_OPEN:
      return;
    case Analyzer::Logical::Condition::STATE_PREDICATE_UNSPECIFIED:
      throw std::invalid_argument(
          "Condition StatePredicate must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown Condition StatePredicate: {} ({}).",
              Analyzer::Logical::Condition::StatePredicate_Name(_predicate),
              static_cast<int>(_predicate)));
  }
}

bool state_predicate_condition::evaluate(
    stock::Symbol symbol, const trading_state& data) const {
  switch (_predicate) {
    case Analyzer::Logical::Condition::CAN_BUY: {
      auto itr = data.market.find(symbol);
      if (itr == data.market.end() || itr->second.one_minute.empty()) {
        return false;
      }
      return itr->second.one_minute(-1).candle.low() < data.available_funds;
    }
    case Analyzer::Logical::Condition::CAN_SELL: {
      auto itr = data.positions.find(symbol);
      return itr != data.positions.end() && !itr->second.empty();
    }
    case Analyzer::Logical::Condition::MARKET_OPEN:
      return data.market_is_open();
    case Analyzer::Logical::Condition::STATE_PREDICATE_UNSPECIFIED:
    default:
      return false;
  }
}

all_of_condition::all_of_condition(
    std::vector<std::unique_ptr<condition>> conditions)
    : _conditions(std::move(conditions)) {
  validate_condition_list(_conditions, "AllOf");
}

bool all_of_condition::evaluate(
    stock::Symbol symbol, const trading_state& data) const {
  for (const std::unique_ptr<condition>& child : _conditions) {
    if (!child->evaluate(symbol, data)) return false;
  }
  return true;
}

any_of_condition::any_of_condition(
    std::vector<std::unique_ptr<condition>> conditions)
    : _conditions(std::move(conditions)) {
  validate_condition_list(_conditions, "AnyOf");
}

bool any_of_condition::evaluate(
    stock::Symbol symbol, const trading_state& data) const {
  for (const std::unique_ptr<condition>& child : _conditions) {
    if (child->evaluate(symbol, data)) return true;
  }
  return false;
}

not_condition::not_condition(std::unique_ptr<condition> child)
    : _child(std::move(child)) {
  if (!_child) {
    throw std::invalid_argument(
        "Not condition requires a non-null child condition.");
  }
}

bool not_condition::evaluate(
    stock::Symbol symbol, const trading_state& data) const {
  return !_child->evaluate(symbol, data);
}

std::unique_ptr<condition> build_condition(
    const Analyzer::Logical::Condition& config,
    const std::function<std::unique_ptr<analyzer>(const Analyzer&)>&
        load_child) {
  if (!load_child) {
    throw std::invalid_argument("Child analyzer loader must not be empty.");
  }

  switch (config.kind_case()) {
    case Analyzer::Logical::Condition::kDecision: {
      const Analyzer::Logical::Condition::DecisionMatch& match =
          config.decision();
      if (!match.has_source()) {
        throw std::invalid_argument(
            "Condition DecisionMatch requires a source analyzer.");
      }
      decision_match_options options;
      options.actions = to_actions(match.actions());
      if (match.has_minimum_confidence()) {
        options.minimum_confidence = match.minimum_confidence();
      }
      options.minimum_exclusive = match.minimum_exclusive();
      if (match.has_maximum_confidence()) {
        options.maximum_confidence = match.maximum_confidence();
      }
      return std::make_unique<decision_match_condition>(
          load_child(match.source()), std::move(options));
    }
    case Analyzer::Logical::Condition::kState:
      return std::make_unique<state_predicate_condition>(config.state());
    case Analyzer::Logical::Condition::kAllOf:
      return std::make_unique<all_of_condition>(
          build_condition_group(config.all_of(), load_child, "all_of"));
    case Analyzer::Logical::Condition::kAnyOf:
      return std::make_unique<any_of_condition>(
          build_condition_group(config.any_of(), load_child, "any_of"));
    case Analyzer::Logical::Condition::kNot: {
      if (!config.has_not_()) {
        throw std::invalid_argument(
            "Condition not requires a child condition.");
      }
      return std::make_unique<not_condition>(
          build_condition(config.not_(), load_child));
    }
    case Analyzer::Logical::Condition::KIND_NOT_SET:
      throw std::invalid_argument("Condition kind must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown Condition kind: {}.",
              static_cast<int>(config.kind_case())));
  }
}

} // namespace howling::logical
