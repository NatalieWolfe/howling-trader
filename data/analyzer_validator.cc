#include "data/analyzer_validator.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "data/analyzer.pb.h"

namespace howling {
namespace {

struct validation_context {
  int total_nodes = 0;
};

void validate_node(
    const Analyzer& analyzer_proto, int depth, validation_context& context);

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
    case Analyzer::Logical::kScope: {
      const Analyzer::Logical::Scope& scope = config.scope();
      std::vector<std::string_view> signal_names;
      signal_names.reserve(static_cast<std::size_t>(scope.signals_size()));
      for (const auto& [name, _] : scope.signals()) {
        signal_names.push_back(name);
      }
      std::sort(signal_names.begin(), signal_names.end());
      for (std::string_view name : signal_names) {
        validate_node(
            scope.signals().at(std::string(name)), depth + 1, context);
      }
      if (scope.has_body()) validate_node(scope.body(), depth + 1, context);
      return;
    }
    case Analyzer::Logical::kSignalReference:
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
