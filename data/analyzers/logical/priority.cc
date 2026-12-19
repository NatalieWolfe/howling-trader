#include "data/analyzers/logical/priority.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

priority_analyzer::priority_analyzer(
    std::vector<std::unique_ptr<analyzer>> children)
    : _children(std::move(children)) {
  if (_children.empty()) {
    throw std::invalid_argument(
        "Priority analyzer requires at least one child analyzer.");
  }
  for (const std::unique_ptr<analyzer>& child : _children) {
    if (!child) {
      throw std::invalid_argument(
          "Priority analyzer children must not be null.");
    }
  }
}

decision
priority_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  std::optional<decision> matched;
  for (const std::unique_ptr<analyzer>& child : _children) {
    const decision child_decision = child->analyze(symbol, data);
    if (child_decision.act == action::NO_ACTION) continue;
    if (!matched.has_value()) matched = child_decision;
  }
  return matched.value_or(NO_ACTION);
}

} // namespace howling::logical
