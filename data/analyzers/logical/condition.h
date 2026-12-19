#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Interface for boolean predicates evaluated over a symbol and state.
 */
class condition {
public:
  virtual ~condition() = default;

  /**
   * @brief Evaluates this predicate for @p symbol against @p data.
   *
   * @param symbol Stock symbol under evaluation.
   * @param data   Current trading session state.
   *
   * @return True if the condition holds, false otherwise.
   */
  [[nodiscard]] virtual bool
  evaluate(stock::Symbol symbol, const trading_state& data) const = 0;
};

/**
 * @brief Configuration options for decision_match_condition.
 */
struct decision_match_options {
  // Permitted actions; if empty, any action matches.
  std::vector<action> actions;
  // Minimum confidence threshold (inclusive unless minimum_exclusive is true).
  std::optional<double> minimum_confidence;
  // If true, uses strict > instead of >= for minimum_confidence.
  bool minimum_exclusive = false;
  // Maximum confidence threshold (inclusive).
  std::optional<double> maximum_confidence;
};

/**
 * @brief Matches a child analyzer's decision against action and confidence
 * bounds.
 */
class decision_match_condition final : public condition {
public:
  /**
   * @brief Constructs a condition matching decisions from @p source.
   *
   * @param source  Child analyzer whose decision is inspected.
   * @param options Action and confidence filter options.
   *
   * @throws std::invalid_argument - When @p source is null or confidence bounds
   *  are non-finite, outside [0.0, 1.0], or inverted.
   */
  explicit decision_match_condition(
      std::unique_ptr<analyzer> source, decision_match_options options = {});

  /**
   * @brief Runs @c source->analyze() and checks action and confidence bounds.
   */
  [[nodiscard]] bool
  evaluate(stock::Symbol symbol, const trading_state& data) const override;

private:
  std::unique_ptr<analyzer> _source;
  decision_match_options _options;
};

/**
 * @brief Evaluates built-in trading_state predicates (CAN_BUY, CAN_SELL,
 * MARKET_OPEN).
 */
class state_predicate_condition final : public condition {
public:
  /**
   * @brief Constructs a condition checking @p predicate.
   *
   * @param predicate State predicate enum value to evaluate.
   *
   * @throws std::invalid_argument - When @p predicate is unspecified or
   * unknown.
   */
  explicit state_predicate_condition(
      Analyzer::Logical::Condition::StatePredicate predicate);

  /**
   * @brief Checks the configured predicate against @p symbol and @p data.
   */
  [[nodiscard]] bool
  evaluate(stock::Symbol symbol, const trading_state& data) const override;

private:
  Analyzer::Logical::Condition::StatePredicate _predicate;
};

/**
 * @brief Short-circuiting logical conjunction (AND) over child conditions.
 */
class all_of_condition final : public condition {
public:
  /**
   * @brief Constructs an AND combinator over @p conditions.
   *
   * @param conditions Non-empty list of non-null child conditions.
   *
   * @throws std::invalid_argument - When @p conditions is empty or contains
   *  null entries.
   */
  explicit all_of_condition(std::vector<std::unique_ptr<condition>> conditions);

  /**
   * @brief Evaluates children in order, returning false on the first mismatch.
   */
  [[nodiscard]] bool
  evaluate(stock::Symbol symbol, const trading_state& data) const override;

private:
  std::vector<std::unique_ptr<condition>> _conditions;
};

/**
 * @brief Short-circuiting logical disjunction (OR) over child conditions.
 */
class any_of_condition final : public condition {
public:
  /**
   * @brief Constructs an OR combinator over @p conditions.
   *
   * @param conditions Non-empty list of non-null child conditions.
   *
   * @throws std::invalid_argument - When @p conditions is empty or contains
   *  null entries.
   */
  explicit any_of_condition(std::vector<std::unique_ptr<condition>> conditions);

  /**
   * @brief Evaluates children in order, returning true on the first match.
   */
  [[nodiscard]] bool
  evaluate(stock::Symbol symbol, const trading_state& data) const override;

private:
  std::vector<std::unique_ptr<condition>> _conditions;
};

/**
 * @brief Logical negation (NOT) wrapping a child condition.
 */
class not_condition final : public condition {
public:
  /**
   * @brief Constructs a NOT combinator inverting @p child.
   *
   * @param child Non-null child condition to negate.
   *
   * @throws std::invalid_argument - When @p child is null.
   */
  explicit not_condition(std::unique_ptr<condition> child);

  /**
   * @brief Returns the logical negation of @c child->evaluate().
   */
  [[nodiscard]] bool
  evaluate(stock::Symbol symbol, const trading_state& data) const override;

private:
  std::unique_ptr<condition> _child;
};

/**
 * @brief Constructs a condition tree from a proto Condition specification.
 *
 * @param config     Proto configuration describing the condition node.
 * @param load_child Callback used to construct nested DecisionMatch sources.
 *
 * @throws std::invalid_argument - When @p load_child is empty or @p config
 *  has missing, invalid, or unknown fields.
 *
 * @return Constructed condition instance.
 */
[[nodiscard]] std::unique_ptr<condition> build_condition(
    const Analyzer::Logical::Condition& config,
    const std::function<std::unique_ptr<analyzer>(const Analyzer&)>&
        load_child);

} // namespace howling::logical
