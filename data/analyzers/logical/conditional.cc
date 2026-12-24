#include "data/analyzers/logical/conditional.h"

#include <memory>
#include <stdexcept>
#include <utility>

#include "data/analyzer.h"
#include "data/analyzers/logical/condition.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

conditional_analyzer::conditional_analyzer(
    std::unique_ptr<condition> predicate,
    std::unique_ptr<analyzer> then_analyzer,
    std::unique_ptr<analyzer> else_analyzer)
    : _predicate(std::move(predicate)),
      _then_analyzer(std::move(then_analyzer)),
      _else_analyzer(std::move(else_analyzer)) {
  if (!_predicate) {
    throw std::invalid_argument(
        "Conditional analyzer requires a non-null condition.");
  }
  if (!_then_analyzer) {
    throw std::invalid_argument(
        "Conditional analyzer requires a non-null then_analyzer.");
  }
}

decision
conditional_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  if (_predicate->evaluate(symbol, data)) {
    return _then_analyzer->analyze(symbol, data);
  }
  if (_else_analyzer != nullptr) {
    return _else_analyzer->analyze(symbol, data);
  }
  return NO_ACTION;
}

} // namespace howling::logical
