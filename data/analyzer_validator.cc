#include "data/analyzer_validator.h"

#include <format>
#include <stdexcept>

#include "data/analyzer.pb.h"

namespace howling {
namespace {

struct validation_context {
  int total_nodes = 0;
};

// Enforces tree depth, total node count, and server-level type constraints.
void validate_node(
    const Analyzer& analyzer_proto, int depth, validation_context& context) {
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
