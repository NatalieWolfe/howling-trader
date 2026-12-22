#pragma once

#include <cstddef>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Test-only analyzer returning fixed, scripted, or callback decisions.
 */
class fake_analyzer : public analyzer {
public:
  /**
   * @brief Callback invoked on each analyze() call.
   */
  using decision_callback =
      std::function<decision(stock::Symbol, const trading_state&)>;

  /**
   * @brief Constructs a fake returning @p fixed_decision on every call.
   *
   * @param fixed_decision Constant decision returned by analyze().
   */
  explicit fake_analyzer(decision fixed_decision = NO_ACTION)
      : _callback([fixed_decision](stock::Symbol, const trading_state&) {
          return fixed_decision;
        }) {}

  /**
   * @brief Constructs a fake returning sequential @p scripted_decisions.
   *
   * @param scripted_decisions Decisions returned in order; returns NO_ACTION
   *  once exhausted.
   */
  explicit fake_analyzer(std::vector<decision> scripted_decisions)
      : _scripted_decisions(std::move(scripted_decisions)) {}

  /**
   * @brief Constructs a fake delegating analyze() to @p callback.
   *
   * @param callback Function invoked on each analyze() call.
   */
  explicit fake_analyzer(decision_callback callback)
      : _callback(std::move(callback)) {}

  /**
   * @brief Records the call and returns the configured or scripted decision.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return Configured, scripted, or callback-produced decision.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override {
    ++_total_calls;
    ++_calls_by_symbol[symbol];
    _called_symbols.push_back(symbol);
    if (_callback) return _callback(symbol, data);
    return _next_scripted_decision();
  }

  /**
   * @brief Replaces behavior with a constant @p next_decision.
   */
  void set_decision(decision next_decision) {
    _callback = [next_decision](stock::Symbol, const trading_state&) {
      return next_decision;
    };
  }

  /**
   * @brief Returns total number of analyze() invocations.
   */
  [[nodiscard]] int total_calls() const { return _total_calls; }

  /**
   * @brief Returns number of analyze() invocations for @p symbol.
   */
  [[nodiscard]] int call_count(stock::Symbol symbol) const {
    auto itr = _calls_by_symbol.find(symbol);
    return itr == _calls_by_symbol.end() ? 0 : itr->second;
  }

  /**
   * @brief Returns the sequence of symbols passed to analyze().
   */
  [[nodiscard]] const std::vector<stock::Symbol>& called_symbols() const {
    return _called_symbols;
  }

private:
  decision _next_scripted_decision() {
    if (_script_index < _scripted_decisions.size()) {
      return _scripted_decisions[_script_index++];
    }
    return NO_ACTION;
  }

  decision_callback _callback;
  std::vector<decision> _scripted_decisions;
  std::size_t _script_index = 0;
  int _total_calls = 0;
  std::unordered_map<stock::Symbol, int> _calls_by_symbol;
  std::vector<stock::Symbol> _called_symbols;
};

} // namespace howling::logical
