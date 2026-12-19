#include "data/analyzers/logical/load_logical_analyzer.h"

#include <format>
#include <memory>
#include <stdexcept>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"

namespace howling::logical {

std::unique_ptr<analyzer> load_logical_analyzer(
    const Analyzer::Logical& config, const analyzer_loader& load_child) {
  if (!load_child) {
    throw std::invalid_argument("Child analyzer loader must not be empty.");
  }

  switch (config.kind_case()) {
    case Analyzer::Logical::kScope:
      throw std::logic_error("Logical Scope analyzer is not yet implemented.");
    case Analyzer::Logical::kSignalReference:
      throw std::logic_error(
          "Logical SignalReference analyzer is not yet implemented.");
    case Analyzer::Logical::kPriority:
      throw std::logic_error(
          "Logical Priority analyzer is not yet implemented.");
    case Analyzer::Logical::kConsensus:
      throw std::logic_error(
          "Logical Consensus analyzer is not yet implemented.");
    case Analyzer::Logical::kWeightedVote:
      throw std::logic_error(
          "Logical WeightedVote analyzer is not yet implemented.");
    case Analyzer::Logical::kConditional:
      throw std::logic_error(
          "Logical Conditional analyzer is not yet implemented.");
    case Analyzer::Logical::kFilter:
      throw std::logic_error("Logical Filter analyzer is not yet implemented.");
    case Analyzer::Logical::kGate:
      throw std::logic_error("Logical Gate analyzer is not yet implemented.");
    case Analyzer::Logical::kWindow:
      throw std::logic_error("Logical Window analyzer is not yet implemented.");
    case Analyzer::Logical::KIND_NOT_SET:
      throw std::invalid_argument("Logical analyzer kind must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown logical analyzer kind: {}.",
              static_cast<int>(config.kind_case())));
  }
}

} // namespace howling::logical
