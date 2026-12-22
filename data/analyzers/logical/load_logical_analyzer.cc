#include "data/analyzers/logical/load_logical_analyzer.h"

#include <format>
#include <memory>
#include <stdexcept>
#include <utility>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/filter.h"
#include "data/analyzers/logical/logical_utils.h"
#include "data/trade.pb.h"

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
    case Analyzer::Logical::kFilter: {
      const Analyzer::Logical::Filter& filter_proto = config.filter();
      if (!filter_proto.has_child()) {
        throw std::invalid_argument(
            "Logical Filter requires a child analyzer.");
      }
      filter_options options;
      options.allow_actions = to_actions(filter_proto.allow_actions());
      if (filter_proto.has_minimum_confidence()) {
        options.minimum_confidence = filter_proto.minimum_confidence();
      }
      options.minimum_exclusive = filter_proto.minimum_exclusive();
      if (filter_proto.has_confidence_scale()) {
        options.confidence_scale = filter_proto.confidence_scale();
      }
      if (filter_proto.fallback_action() != trading::ACTION_UNSPECIFIED) {
        options.fallback_action = to_action(filter_proto.fallback_action());
      }
      return std::make_unique<filter_analyzer>(
          load_child(filter_proto.child()), std::move(options));
    }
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
