#pragma once

#include <memory>

#include "data/analyzer.h"
#include "data/analyzers/logical/condition.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Routes analysis to @c then_analyzer or @c else_analyzer based on a
 * condition predicate.
 */
class conditional_analyzer final : public analyzer {
public:
  /**
   * @brief Constructs a conditional analyzer with required @p predicate and
   *  @p then_analyzer, and optional @p else_analyzer.
   *
   * @param predicate
   *  Non-null boolean condition evaluated per tick.
   * @param then_analyzer
   *  Non-null analyzer invoked when @p predicate is true.
   * @param else_analyzer
   *  Optional analyzer invoked when @p predicate is false; null returns
   *  NO_ACTION.
   *
   * @throws std::invalid_argument - When @p predicate or @p then_analyzer is
   *  null.
   */
  conditional_analyzer(
      std::unique_ptr<condition> predicate,
      std::unique_ptr<analyzer> then_analyzer,
      std::unique_ptr<analyzer> else_analyzer = nullptr);

  /**
   * @brief Evaluates the predicate and delegates to the matching branch.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading session state.
   *
   * @return Decision from @c then_analyzer or @c else_analyzer, or NO_ACTION
   *  when the predicate is false and no @c else_analyzer is configured.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::unique_ptr<condition> _predicate;
  std::unique_ptr<analyzer> _then_analyzer;
  std::unique_ptr<analyzer> _else_analyzer;
};

} // namespace howling::logical
