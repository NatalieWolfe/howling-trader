#pragma once

#include <string>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Analyzer resolving a named signal from the enclosing Scope cache.
 */
class signal_reference_analyzer : public analyzer {
public:
  /**
   * @brief Constructs a reference to the scoped signal named @p name.
   *
   * @param name Non-empty signal identifier declared in an enclosing Scope.
   *
   * @throws std::invalid_argument - When @p name is empty.
   */
  explicit signal_reference_analyzer(std::string name);

  /**
   * @brief Looks up the cached decision for this signal on @p symbol.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state (unused).
   *
   * @throws std::runtime_error - When the signal name is unbound for @p symbol.
   *
   * @return Cached decision from the innermost matching Scope frame.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  std::string _name;
};

} // namespace howling::logical
