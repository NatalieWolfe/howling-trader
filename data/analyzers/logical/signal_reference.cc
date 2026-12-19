#include "data/analyzers/logical/signal_reference.h"

#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "data/analyzer.h"
#include "data/analyzers/logical/signal_cache.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

signal_reference_analyzer::signal_reference_analyzer(std::string name)
    : _name(std::move(name)) {
  if (_name.empty()) {
    throw std::invalid_argument(
        "Logical SignalReference requires a non-empty signal name.");
  }
}

decision signal_reference_analyzer::analyze(
    stock::Symbol symbol, const trading_state& data) {
  (void)data;
  std::optional<decision> cached = signal_cache::lookup(symbol, _name);
  if (!cached.has_value()) {
    throw std::runtime_error(
        std::format("SignalReference '{}' is not bound in scope.", _name));
  }
  return *cached;
}

} // namespace howling::logical
