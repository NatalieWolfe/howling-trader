#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {

/**
 * @brief Lexical signal scope evaluating named signals once per bar.
 *
 * Evaluates all declared signals in deterministic topological order within a
 * per-symbol thread-local cache frame, then evaluates the scope body.
 */
class scope_analyzer : public analyzer {
public:
  /**
   * @brief Constructs a scope analyzer from pre-built signal analyzers.
   *
   * @param signals
   *  Map from non-empty signal name to analyzer instance.
   * @param body
   *  Body analyzer evaluated after all scoped signals.
   * @param dependencies
   *  Optional intra-scope dependency edges mapping each signal name to the
   *  signal names it references.
   *
   * @throws std::invalid_argument - When @p signals is empty, any key is empty,
   *  any analyzer pointer is null, or @p dependencies contains a cycle.
   */
  scope_analyzer(
      std::unordered_map<std::string, std::unique_ptr<analyzer>> signals,
      std::unique_ptr<analyzer> body,
      std::unordered_map<std::string, std::vector<std::string>> dependencies =
          {});

  /**
   * @brief Constructs a scope analyzer from a proto Scope configuration.
   *
   * Extracts free SignalReference dependencies per signal while respecting
   * inner Scope shadowing and rejects cyclic signal definitions.
   *
   * @param config     Proto Scope configuration.
   * @param load_child Callback used to construct child analyzers.
   *
   * @throws std::invalid_argument - When @p load_child is empty, @p config is
   *  structurally invalid, or its signals contain a dependency cycle.
   */
  scope_analyzer(
      const Analyzer::Logical::Scope& config,
      const std::function<std::unique_ptr<analyzer>(const Analyzer&)>&
          load_child);

  /**
   * @brief Evaluates scoped signals in topological order, then the body.
   *
   * Opens a signal_cache::scoped_frame for @p symbol so signals and the body
   * can resolve cached decisions via SignalReference, then pops the frame.
   *
   * @param symbol Stock symbol being analyzed.
   * @param data   Current trading state.
   *
   * @return Decision produced by the scope body analyzer.
   */
  decision analyze(stock::Symbol symbol, const trading_state& data) override;

private:
  struct _signal_entry {
    std::string name;
    std::unique_ptr<analyzer> signal;
  };

  std::vector<_signal_entry> _ordered_signals;
  std::unique_ptr<analyzer> _body;
};

} // namespace howling::logical
