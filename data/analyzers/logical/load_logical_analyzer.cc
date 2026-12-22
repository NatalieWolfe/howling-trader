#include "data/analyzers/logical/load_logical_analyzer.h"

#include <cstddef>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/condition.h"
#include "data/analyzers/logical/conditional.h"
#include "data/analyzers/logical/consensus.h"
#include "data/analyzers/logical/filter.h"
#include "data/analyzers/logical/gate.h"
#include "data/analyzers/logical/logical_utils.h"
#include "data/analyzers/logical/priority.h"
#include "data/analyzers/logical/scope.h"
#include "data/analyzers/logical/signal_reference.h"
#include "data/analyzers/logical/weighted_vote.h"
#include "data/analyzers/logical/window.h"
#include "data/trade.pb.h"

namespace howling::logical {
namespace {

aggregation_method
to_aggregation_method(Analyzer::Logical::AggregationMethod proto_aggregation) {
  switch (proto_aggregation) {
    case Analyzer::Logical::AGGREGATION_METHOD_UNSPECIFIED:
    case Analyzer::Logical::MEAN:
      return aggregation_method::MEAN;
    case Analyzer::Logical::MINIMUM:
      return aggregation_method::MINIMUM;
    case Analyzer::Logical::MAXIMUM:
      return aggregation_method::MAXIMUM;
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown logical consensus confidence_aggregation: {} ({}).",
              Analyzer::Logical::AggregationMethod_Name(proto_aggregation),
              static_cast<int>(proto_aggregation)));
  }
}

window_mode to_window_mode(Analyzer::Logical::Window::Mode proto_mode) {
  switch (proto_mode) {
    case Analyzer::Logical::Window::MODE_UNSPECIFIED:
    case Analyzer::Logical::Window::TOP_MEAN_CONFIDENCE:
      return window_mode::TOP_MEAN_CONFIDENCE;
    case Analyzer::Logical::Window::MAJORITY_VOTE:
      return window_mode::MAJORITY_VOTE;
    case Analyzer::Logical::Window::ALL_AGREE:
      return window_mode::ALL_AGREE;
    case Analyzer::Logical::Window::CONSECUTIVE:
      return window_mode::CONSECUTIVE;
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown Logical Window mode: {} ({}).",
              Analyzer::Logical::Window::Mode_Name(proto_mode),
              static_cast<int>(proto_mode)));
  }
}

} // namespace

std::unique_ptr<analyzer> load_logical_analyzer(
    const Analyzer::Logical& config, const analyzer_loader& load_child) {
  if (!load_child) {
    throw std::invalid_argument("Child analyzer loader must not be empty.");
  }

  switch (config.kind_case()) {
    case Analyzer::Logical::kScope:
      return std::make_unique<scope_analyzer>(config.scope(), load_child);
    case Analyzer::Logical::kSignalReference:
      return std::make_unique<signal_reference_analyzer>(
          config.signal_reference().name());
    case Analyzer::Logical::kPriority: {
      const Analyzer::Logical::Priority& priority_config = config.priority();
      std::vector<std::unique_ptr<analyzer>> children;
      children.reserve(
          static_cast<std::size_t>(priority_config.children_size()));
      for (const Analyzer& child_proto : priority_config.children()) {
        children.push_back(load_child(child_proto));
      }
      return std::make_unique<priority_analyzer>(std::move(children));
    }
    case Analyzer::Logical::kConsensus: {
      const Analyzer::Logical::Consensus& consensus_config = config.consensus();
      std::vector<std::unique_ptr<analyzer>> children;
      children.reserve(
          static_cast<std::size_t>(consensus_config.children_size()));
      for (const Analyzer& child_proto : consensus_config.children()) {
        children.push_back(load_child(child_proto));
      }
      const consensus_options options{
          .minimum_agreement = consensus_config.minimum_agreement(),
          .aggregation =
              to_aggregation_method(consensus_config.confidence_aggregation()),
          .obey_hold = consensus_config.obey_hold(),
      };
      return std::make_unique<consensus_analyzer>(std::move(children), options);
    }
    case Analyzer::Logical::kWeightedVote: {
      const Analyzer::Logical::WeightedVote& vote = config.weighted_vote();
      std::vector<weighted_vote_entry> entries;
      entries.reserve(static_cast<std::size_t>(vote.entries_size()));
      for (const Analyzer::Logical::WeightedVote::Entry& entry_proto :
           vote.entries()) {
        if (!entry_proto.has_analyzer()) {
          throw std::invalid_argument(
              "Logical WeightedVote entry requires an analyzer.");
        }
        entries.push_back(
            {.child = load_child(entry_proto.analyzer()),
             .weight = entry_proto.weight()});
      }
      weighted_vote_options options;
      if (vote.has_buy_threshold()) {
        options.buy_threshold = vote.buy_threshold();
      }
      if (vote.has_sell_threshold()) {
        options.sell_threshold = vote.sell_threshold();
      }
      options.hold_dampens = vote.hold_dampens();
      return std::make_unique<weighted_vote_analyzer>(
          std::move(entries), options);
    }
    case Analyzer::Logical::kConditional: {
      const Analyzer::Logical::Conditional& conditional = config.conditional();
      if (!conditional.has_condition()) {
        throw std::invalid_argument(
            "Logical Conditional requires a condition.");
      }
      if (!conditional.has_then_analyzer()) {
        throw std::invalid_argument(
            "Logical Conditional requires a then_analyzer.");
      }
      std::unique_ptr<condition> predicate =
          build_condition(conditional.condition(), load_child);
      std::unique_ptr<analyzer> then_analyzer =
          load_child(conditional.then_analyzer());
      std::unique_ptr<analyzer> else_analyzer = conditional.has_else_analyzer()
          ? load_child(conditional.else_analyzer())
          : nullptr;
      return std::make_unique<conditional_analyzer>(
          std::move(predicate),
          std::move(then_analyzer),
          std::move(else_analyzer));
    }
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
    case Analyzer::Logical::kGate: {
      const Analyzer::Logical::Gate& gate_config = config.gate();
      if (!gate_config.has_gate()) {
        throw std::invalid_argument("Logical Gate requires a gate analyzer.");
      }
      if (!gate_config.has_target()) {
        throw std::invalid_argument("Logical Gate requires a target analyzer.");
      }
      gate_analyzer::options options;
      if (!gate_config.gated_actions().empty()) {
        options.gated_actions = to_actions(gate_config.gated_actions());
      }
      switch (gate_config.taper_mode()) {
        case Analyzer::Logical::Gate::TAPER_MODE_UNSPECIFIED:
        case Analyzer::Logical::Gate::NO_TAPER:
          options.taper_mode = gate_taper_mode::NO_TAPER;
          break;
        case Analyzer::Logical::Gate::LINEAR_THRESHOLD:
          options.taper_mode = gate_taper_mode::LINEAR_THRESHOLD;
          break;
        case Analyzer::Logical::Gate::MULTIPLICATIVE:
          options.taper_mode = gate_taper_mode::MULTIPLICATIVE;
          break;
        default:
          throw std::invalid_argument(
              std::format(
                  "Unknown Logical Gate taper_mode: {} ({}).",
                  Analyzer::Logical::Gate::TaperMode_Name(
                      gate_config.taper_mode()),
                  static_cast<int>(gate_config.taper_mode())));
      }
      if (gate_config.has_block_threshold()) {
        options.block_threshold = gate_config.block_threshold();
      }
      options.passthrough_gate_sell = gate_config.passthrough_gate_sell();
      return std::make_unique<gate_analyzer>(
          load_child(gate_config.gate()),
          load_child(gate_config.target()),
          std::move(options));
    }
    case Analyzer::Logical::kWindow: {
      const Analyzer::Logical::Window& window_proto = config.window();
      if (!window_proto.has_child()) {
        throw std::invalid_argument(
            "Logical Window requires a child analyzer.");
      }
      window_options options;
      options.size = window_proto.size();
      options.minimum_samples = window_proto.minimum_samples();
      options.mode = to_window_mode(window_proto.mode());
      return std::make_unique<window_analyzer>(
          load_child(window_proto.child()), options);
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

} // namespace howling::logical
