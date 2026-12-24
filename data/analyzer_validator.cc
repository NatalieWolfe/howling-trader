#include "data/analyzer_validator.h"

#include <cstddef>
#include <format>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "data/analyzer.pb.h"

namespace howling {
namespace {

struct validation_context {
  int total_nodes = 0;
  std::unordered_map<std::string, int> bound_signal_counts;
};

// RAII guard tracking signal names bound by enclosing Scope nodes.
class scope_binding_guard {
public:
  scope_binding_guard(
      std::unordered_map<std::string, int>& counts,
      const std::set<std::string>& names)
      : _counts(counts), _names(names) {
    for (const std::string& name : _names) ++_counts[name];
  }

  ~scope_binding_guard() {
    for (const std::string& name : _names) {
      auto itr = _counts.find(name);
      if (itr != _counts.end() && --itr->second == 0) _counts.erase(itr);
    }
  }

  scope_binding_guard(const scope_binding_guard&) = delete;
  scope_binding_guard& operator=(const scope_binding_guard&) = delete;

private:
  std::unordered_map<std::string, int>& _counts;
  const std::set<std::string>& _names;
};

void validate_node(
    const Analyzer& analyzer_proto, int depth, validation_context& context);

void collect_free_references_in_condition(
    const Analyzer::Logical::Condition& condition,
    const std::unordered_set<std::string>& shadowed,
    std::set<std::string>& free_references);

// Checks tree depth and total node limits for both Analyzer and Condition
// nodes.
void check_tree_limits(int depth, validation_context& context) {
  if (depth > MAX_ANALYZER_DEPTH) {
    throw std::invalid_argument(
        std::format(
            "Analyzer tree depth {} exceeds maximum {}.",
            depth,
            MAX_ANALYZER_DEPTH));
  }
  ++context.total_nodes;
  if (context.total_nodes > MAX_ANALYZER_NODES) {
    throw std::invalid_argument(
        std::format(
            "Analyzer node count exceeds maximum {}.", MAX_ANALYZER_NODES));
  }
}

// Collects unbound SignalReference names reachable within an Analyzer subtree.
void collect_free_references_in_analyzer(
    const Analyzer& analyzer_proto,
    const std::unordered_set<std::string>& shadowed,
    std::set<std::string>& free_references) {
  if (analyzer_proto.type_case() != Analyzer::kLogical) return;
  const Analyzer::Logical& logical = analyzer_proto.logical();
  switch (logical.kind_case()) {
    case Analyzer::Logical::kSignalReference: {
      const std::string& name = logical.signal_reference().name();
      if (!shadowed.contains(name)) free_references.insert(name);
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
            signal_proto, inner_shadowed, free_references);
      }
      if (inner.has_body()) {
        collect_free_references_in_analyzer(
            inner.body(), inner_shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kPriority: {
      for (const Analyzer& child : logical.priority().children()) {
        collect_free_references_in_analyzer(child, shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kConsensus: {
      for (const Analyzer& child : logical.consensus().children()) {
        collect_free_references_in_analyzer(child, shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kWeightedVote: {
      for (const Analyzer::Logical::WeightedVote::Entry& entry :
           logical.weighted_vote().entries()) {
        if (entry.has_analyzer()) {
          collect_free_references_in_analyzer(
              entry.analyzer(), shadowed, free_references);
        }
      }
      return;
    }
    case Analyzer::Logical::kConditional: {
      const Analyzer::Logical::Conditional& conditional = logical.conditional();
      if (conditional.has_condition()) {
        collect_free_references_in_condition(
            conditional.condition(), shadowed, free_references);
      }
      if (conditional.has_then_analyzer()) {
        collect_free_references_in_analyzer(
            conditional.then_analyzer(), shadowed, free_references);
      }
      if (conditional.has_else_analyzer()) {
        collect_free_references_in_analyzer(
            conditional.else_analyzer(), shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kFilter: {
      if (logical.filter().has_child()) {
        collect_free_references_in_analyzer(
            logical.filter().child(), shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kGate: {
      if (logical.gate().has_gate()) {
        collect_free_references_in_analyzer(
            logical.gate().gate(), shadowed, free_references);
      }
      if (logical.gate().has_target()) {
        collect_free_references_in_analyzer(
            logical.gate().target(), shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::kWindow: {
      if (logical.window().has_child()) {
        collect_free_references_in_analyzer(
            logical.window().child(), shadowed, free_references);
      }
      return;
    }
    default:
      return;
  }
}

// Collects unbound SignalReference names reachable within a Condition subtree.
void collect_free_references_in_condition(
    const Analyzer::Logical::Condition& condition,
    const std::unordered_set<std::string>& shadowed,
    std::set<std::string>& free_references) {
  switch (condition.kind_case()) {
    case Analyzer::Logical::Condition::kDecision: {
      if (condition.decision().has_source()) {
        collect_free_references_in_analyzer(
            condition.decision().source(), shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kAllOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.all_of().conditions()) {
        collect_free_references_in_condition(child, shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kAnyOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.any_of().conditions()) {
        collect_free_references_in_condition(child, shadowed, free_references);
      }
      return;
    }
    case Analyzer::Logical::Condition::kNot: {
      if (condition.has_not_()) {
        collect_free_references_in_condition(
            condition.not_(), shadowed, free_references);
      }
      return;
    }
    default:
      return;
  }
}

// Verifies that Scope signal definitions form an acyclic dependency graph.
void check_scope_acyclic(
    const Analyzer::Logical::Scope& scope,
    const std::set<std::string>& signal_names) {
  std::unordered_map<std::string, std::vector<std::string>> dependents;
  std::unordered_map<std::string, int> in_degree;
  for (const std::string& name : signal_names) in_degree[name] = 0;

  std::unordered_set<std::string> empty_shadowed;
  for (const std::string& name : signal_names) {
    std::set<std::string> free_references;
    collect_free_references_in_analyzer(
        scope.signals().at(name), empty_shadowed, free_references);
    for (const std::string& dependency : free_references) {
      if (!signal_names.contains(dependency)) continue;
      dependents[dependency].push_back(name);
      ++in_degree[name];
    }
  }

  std::set<std::string> ready;
  for (const std::string& name : signal_names) {
    if (in_degree[name] == 0) ready.insert(name);
  }

  std::size_t sorted_count = 0;
  while (!ready.empty()) {
    const std::string current = *ready.begin();
    ready.erase(ready.begin());
    ++sorted_count;
    auto dependent_itr = dependents.find(current);
    if (dependent_itr == dependents.end()) continue;
    for (const std::string& dependent : dependent_itr->second) {
      if (--in_degree[dependent] == 0) ready.insert(dependent);
    }
  }

  if (sorted_count != signal_names.size()) {
    throw std::invalid_argument(
        "Logical Scope contains a cyclic signal dependency.");
  }
}

// Validates a Scope subtree's structure, signal bindings, and acyclicity.
void validate_scope(
    const Analyzer::Logical::Scope& scope,
    int depth,
    validation_context& context) {
  std::set<std::string> signal_names;
  for (const auto& [name, _] : scope.signals()) signal_names.insert(name);

  scope_binding_guard binding_guard(context.bound_signal_counts, signal_names);
  for (const std::string& name : signal_names) {
    validate_node(scope.signals().at(name), depth + 1, context);
  }
  if (scope.has_body()) validate_node(scope.body(), depth + 1, context);
  check_scope_acyclic(scope, signal_names);
}

// Validates that a SignalReference resolves to an enclosing Scope binding.
void validate_signal_reference(
    const Analyzer::Logical::SignalReference& reference,
    const validation_context& context) {
  if (reference.name().empty()) {
    throw std::invalid_argument(
        "Logical SignalReference requires a non-empty signal name.");
  }
  if (!context.bound_signal_counts.contains(reference.name())) {
    throw std::invalid_argument(
        std::format(
            "Logical SignalReference '{}' is not bound in an enclosing Scope.",
            reference.name()));
  }
}

// Traverses a Condition subtree to enforce depth, node count, and nested
// analyzer structural constraints.
void validate_condition(
    const Analyzer::Logical::Condition& condition,
    int depth,
    validation_context& context) {
  check_tree_limits(depth, context);

  switch (condition.kind_case()) {
    case Analyzer::Logical::Condition::kDecision: {
      if (condition.decision().has_source()) {
        validate_node(condition.decision().source(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::Condition::kState:
      return;
    case Analyzer::Logical::Condition::kAllOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.all_of().conditions()) {
        validate_condition(child, depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::Condition::kAnyOf: {
      for (const Analyzer::Logical::Condition& child :
           condition.any_of().conditions()) {
        validate_condition(child, depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::Condition::kNot: {
      if (condition.has_not_()) {
        validate_condition(condition.not_(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::Condition::KIND_NOT_SET:
      throw std::invalid_argument("Condition kind must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown condition kind: {}.",
              static_cast<int>(condition.kind_case())));
  }
}

// Traverses a Logical analyzer subtree to enforce server-level structural
// constraints.
void validate_logical(
    const Analyzer::Logical& config, int depth, validation_context& context) {
  switch (config.kind_case()) {
    case Analyzer::Logical::kScope:
      validate_scope(config.scope(), depth, context);
      return;
    case Analyzer::Logical::kSignalReference:
      validate_signal_reference(config.signal_reference(), context);
      return;
    case Analyzer::Logical::kPriority: {
      for (const Analyzer& child : config.priority().children()) {
        validate_node(child, depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::kConsensus: {
      for (const Analyzer& child : config.consensus().children()) {
        validate_node(child, depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::kWeightedVote: {
      for (const Analyzer::Logical::WeightedVote::Entry& entry :
           config.weighted_vote().entries()) {
        if (entry.has_analyzer()) {
          validate_node(entry.analyzer(), depth + 1, context);
        }
      }
      return;
    }
    case Analyzer::Logical::kConditional: {
      const Analyzer::Logical::Conditional& conditional = config.conditional();
      if (conditional.has_condition()) {
        validate_condition(conditional.condition(), depth + 1, context);
      }
      if (conditional.has_then_analyzer()) {
        validate_node(conditional.then_analyzer(), depth + 1, context);
      }
      if (conditional.has_else_analyzer()) {
        validate_node(conditional.else_analyzer(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::kFilter: {
      if (config.filter().has_child()) {
        validate_node(config.filter().child(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::kGate: {
      if (config.gate().has_gate()) {
        validate_node(config.gate().gate(), depth + 1, context);
      }
      if (config.gate().has_target()) {
        validate_node(config.gate().target(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::kWindow: {
      if (config.window().size() > MAX_WINDOW_SIZE) {
        throw std::invalid_argument(
            std::format(
                "Logical Window size must not exceed {}.", MAX_WINDOW_SIZE));
      }
      if (config.window().has_child()) {
        validate_node(config.window().child(), depth + 1, context);
      }
      return;
    }
    case Analyzer::Logical::KIND_NOT_SET:
      throw std::invalid_argument("Logical analyzer kind must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown logical analyzer kind: {}.",
              static_cast<int>(config.kind_case())));
  }
}

// Enforces tree depth, total node count, and server-level type constraints.
void validate_node(
    const Analyzer& analyzer_proto, int depth, validation_context& context) {
  check_tree_limits(depth, context);

  switch (analyzer_proto.type_case()) {
    case Analyzer::kNoop:
    case Analyzer::kAtr:
    case Analyzer::kBollinger:
    case Analyzer::kCmf:
    case Analyzer::kEmaRibbon:
    case Analyzer::kGapMomentum:
    case Analyzer::kHowling:
    case Analyzer::kMacd:
    case Analyzer::kMarketHours:
    case Analyzer::kPivotPoints:
    case Analyzer::kProfit:
    case Analyzer::kRsi:
    case Analyzer::kVwap:
      return;
    case Analyzer::kLogical: {
      validate_logical(analyzer_proto.logical(), depth, context);
      return;
    }
    case Analyzer::kZigZag:
      throw std::invalid_argument(
          "ZigZag analyzer is not supported without full history.");
    case Analyzer::TYPE_NOT_SET:
      throw std::invalid_argument("Analyzer type must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown analyzer type: {} ({}).",
              Analyzer::Type_Name(
                  static_cast<Analyzer::Type>(analyzer_proto.type_case())),
              static_cast<int>(analyzer_proto.type_case())));
  }
}

} // namespace

void validate_analyzer(const Analyzer& analyzer_proto) {
  validation_context context;
  validate_node(analyzer_proto, /*depth=*/1, context);
}

} // namespace howling
