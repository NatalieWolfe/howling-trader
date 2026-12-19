#pragma once

#include <memory>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Combinator analyzer that returns the first non-NO_ACTION child
 * decision in priority order.
 *
 * Always evaluates every child analyzer on each bar so stateful child analyzers
 * remain warm.
 *
 * Thread-compatible: external synchronization is required for concurrent
 * access.
 */
class priority_analyzer : public analyzer {
public:
  /**
   * @brief Constructs a priority analyzer from an ordered list of children.
   *
   * @param children
   *  Ordered child analyzers evaluated from highest to lowest priority.
   *
   * @throws std::invalid_argument - When @p children is empty or contains a
   * null entry.
   */
  explicit priority_analyzer(std::vector<std::unique_ptr<analyzer>> children);

  /**
   * @brief Evaluates all children in order and returns the first non-NO_ACTION
   * decision.
   *
   * @param symbol Stock symbol to analyze.
   * @param data   Current trading state.
   *
   * @return First non-NO_ACTION child decision, or NO_ACTION if all children
   *  return NO_ACTION.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::vector<std::unique_ptr<analyzer>> _children;
};

} // namespace howling::logical
