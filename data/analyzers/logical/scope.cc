#include "data/analyzers/logical/scope.h"

#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/signal_cache.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"

namespace howling::logical {
namespace {

void collect_free_references_in_condition(
    const Analyzer::Logical::Condition& condition,
    const std::unordered_set<std::string>& shadowed,
    std::vector<std::string>& references);

void collect_free_references_in_analyzer(
    const Analyzer& analyzer_proto,
    const std::unordered_set<std::string>& shadowed,
    std::vector<std::string>& references) {
  if (analyzer_proto.type_case() != Analyzer::kLogical) return;
  const Analyzer::Logical& logical = analyzer_proto.logical();
  switch (logical.kind_case()) {
    case Analyzer::Logical::kSignalReference: {
      const std::string& name = logical.signal_reference().name();
      if (!shadowed.contains(name)) references.push_back(name);
      return;
    }
    case Analyzer::Logical::kScope: {
      const Analyzer::Logical::Scope& inner = logical.scope();
      std::unordered_set<std::string> inner_shadowed = shadowed;
      for (const auto& [name, _] : inner.signals()) {
        inner_shadowed.insert(name);
      }
      for (const auto& [_, signal_proto] : inner.signals()) {
        collect_free_references_in_analyzer(
            signal_proto, inner_shadowed, references);
      }
      if (inner.has_body()) {
        collect_free_references_in_analyzer(
            inner.body(), inner_shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kPriority: {
      for (const Analyzer& child : logical.priority().children()) {
        collect_free_references_in_analyzer(child, shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kConsensus: {
      for (const Analyzer& child : logical.consensus().children()) {
        collect_free_references_in_analyzer(child, shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kWeightedVote: {
      for (const Analyzer::Logical::WeightedVote::Entry& entry :
           logical.weighted_vote().entries()) {
        if (entry.has_analyzer()) {
          collect_free_references_in_analyzer(
              entry.analyzer(), shadowed, references);
        }
      }
      return;
    }
    case Analyzer::Logical::kConditional: {
      const Analyzer::Logical::Conditional& conditional = logical.conditional();
      if (conditional.has_condition()) {
        collect_free_references_in_condition(
            conditional.condition(), shadowed, references);
      }
      if (conditional.has_then_analyzer()) {
        collect_free_references_in_analyzer(
            conditional.then_analyzer(), shadowed, references);
      }
      if (conditional.has_else_analyzer()) {
        collect_free_references_in_analyzer(
            conditional.else_analyzer(), shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kFilter: {
      if (logical.filter().has_child()) {
        collect_free_references_in_analyzer(
            logical.filter().child(), shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kGate: {
      if (logical.gate().has_gate()) {
        collect_free_references_in_analyzer(
            logical.gate().gate(), shadowed, references);
      }
      if (logical.gate().has_target()) {
        collect_free_references_in_analyzer(
            logical.gate().target(), shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::kWindow: {
      if (logical.window().has_child()) {
        collect_free_references_in_analyzer(
            logical.window().child(), shadowed, references);
      }
      return;
    }
    default:
      return;
  }
}

void collect_free_references_in_condition(
    const Analyzer::Logical::Condition& condition,
    const std::unordered_set<std::string>& shadowed,
    std::vector<std::string>& references) {
  switch (condition.kind_case()) {
    case Analyzer::Logical::Condition::kDecision: {
      if (condition.decision().has_source()) {
        collect_free_references_in_analyzer(
            condition.decision().source(), shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kAllOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.all_of().conditions()) {
        collect_free_references_in_condition(child, shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kAnyOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.any_of().conditions()) {
        collect_free_references_in_condition(child, shadowed, references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kNot: {
      if (condition.has_not_()) {
        collect_free_references_in_condition(
            condition.not_(), shadowed, references);
      }
      return;
    }
    default:
      return;
  }
}

std::unordered_map<std::string, std::vector<std::string>>
extract_scope_dependencies(const Analyzer::Logical::Scope& scope) {
  std::unordered_map<std::string, std::vector<std::string>> dependencies;
  std::unordered_set<std::string> empty_shadowed;
  for (const auto& [name, signal_proto] : scope.signals()) {
    std::vector<std::string> references;
    collect_free_references_in_analyzer(
        signal_proto, empty_shadowed, references);
    dependencies.emplace(name, std::move(references));
  }
  return dependencies;
}

std::vector<std::string> compute_topological_order(
    const std::set<std::string>& signal_names,
    const std::unordered_map<std::string, std::vector<std::string>>&
        dependencies) {
  std::unordered_map<std::string, std::vector<std::string>> dependents;
  std::unordered_map<std::string, int> in_degree;
  for (const std::string& name : signal_names) in_degree[name] = 0;

  for (const std::string& name : signal_names) {
    auto dependency_itr = dependencies.find(name);
    if (dependency_itr == dependencies.end()) continue;
    std::unordered_set<std::string> unique_dependencies;
    for (const std::string& dependency : dependency_itr->second) {
      if (!signal_names.contains(dependency)) continue;
      if (unique_dependencies.insert(dependency).second) {
        dependents[dependency].push_back(name);
        ++in_degree[name];
      }
    }
  }

  std::set<std::string> ready;
  for (const std::string& name : signal_names) {
    if (in_degree[name] == 0) ready.insert(name);
  }

  std::vector<std::string> sorted;
  sorted.reserve(signal_names.size());
  while (!ready.empty()) {
    std::string current = *ready.begin();
    ready.erase(ready.begin());
    auto dependent_itr = dependents.find(current);
    if (dependent_itr != dependents.end()) {
      for (const std::string& dependent : dependent_itr->second) {
        if (--in_degree[dependent] == 0) ready.insert(dependent);
      }
    }
    sorted.push_back(std::move(current));
  }

  if (sorted.size() != signal_names.size()) {
    throw std::invalid_argument(
        "Logical Scope contains a cyclic signal dependency.");
  }
  return sorted;
}

} // namespace

scope_analyzer::scope_analyzer(
    std::unordered_map<std::string, std::unique_ptr<analyzer>> signals,
    std::unique_ptr<analyzer> body,
    std::unordered_map<std::string, std::vector<std::string>> dependencies)
    : _body(std::move(body)) {
  if (signals.empty()) {
    throw std::invalid_argument(
        "Logical Scope requires at least one named signal.");
  }
  if (_body == nullptr) {
    throw std::invalid_argument("Logical Scope requires a body analyzer.");
  }

  std::set<std::string> signal_names;
  for (const auto& [name, signal] : signals) {
    if (name.empty()) {
      throw std::invalid_argument(
          "Logical Scope signal names must not be empty.");
    }
    if (signal == nullptr) {
      throw std::invalid_argument(
          "Logical Scope signal analyzer must not be null.");
    }
    signal_names.insert(name);
  }

  std::vector<std::string> evaluation_order =
      compute_topological_order(signal_names, dependencies);
  _ordered_signals.reserve(evaluation_order.size());
  for (std::string& name : evaluation_order) {
    std::unique_ptr<analyzer> signal = std::move(signals.at(name));
    _ordered_signals.push_back(
        _signal_entry{.name = std::move(name), .signal = std::move(signal)});
  }
}

scope_analyzer::scope_analyzer(
    const Analyzer::Logical::Scope& config,
    const std::function<std::unique_ptr<analyzer>(const Analyzer&)>&
        load_child) {
  if (!load_child) {
    throw std::invalid_argument("Child analyzer loader must not be empty.");
  }
  if (config.signals().empty()) {
    throw std::invalid_argument(
        "Logical Scope requires at least one named signal.");
  }
  if (!config.has_body()) {
    throw std::invalid_argument("Logical Scope requires a body analyzer.");
  }

  std::set<std::string> signal_names;
  for (const auto& [name, _] : config.signals()) {
    if (name.empty()) {
      throw std::invalid_argument(
          "Logical Scope signal names must not be empty.");
    }
    signal_names.insert(name);
  }

  std::unordered_map<std::string, std::vector<std::string>> dependencies =
      extract_scope_dependencies(config);
  std::vector<std::string> evaluation_order =
      compute_topological_order(signal_names, dependencies);

  _ordered_signals.reserve(evaluation_order.size());
  for (std::string& name : evaluation_order) {
    std::unique_ptr<analyzer> child = load_child(config.signals().at(name));
    if (child == nullptr) {
      throw std::invalid_argument(
          "Logical Scope signal analyzer must not be null.");
    }
    _ordered_signals.push_back(
        _signal_entry{.name = std::move(name), .signal = std::move(child)});
  }

  _body = load_child(config.body());
  if (_body == nullptr) {
    throw std::invalid_argument("Logical Scope requires a body analyzer.");
  }
}

decision
scope_analyzer::analyze(stock::Symbol symbol, const trading_state& data) {
  signal_cache::scoped_frame frame(symbol);
  for (_signal_entry& entry : _ordered_signals) {
    frame.insert(entry.name, entry.signal->analyze(symbol, data));
  }
  return _body->analyze(symbol, data);
}

} // namespace howling::logical
