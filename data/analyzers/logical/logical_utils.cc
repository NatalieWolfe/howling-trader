#include "data/analyzers/logical/logical_utils.h"

#include <cstddef>
#include <format>
#include <stdexcept>
#include <vector>

#include "data/analyzer.h"
#include "data/trade.pb.h"
#include "google/protobuf/repeated_field.h"

namespace howling::logical {

action to_action(trading::Action proto_action) {
  switch (proto_action) {
    case trading::NO_ACTION:
      return action::NO_ACTION;
    case trading::HOLD:
      return action::HOLD;
    case trading::BUY:
      return action::BUY;
    case trading::SELL:
      return action::SELL;
    case trading::ACTION_UNSPECIFIED:
      throw std::invalid_argument("Logical action must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown logical action: {} ({}).",
              trading::Action_Name(proto_action),
              static_cast<int>(proto_action)));
  }
}

std::vector<action>
to_actions(const google::protobuf::RepeatedField<int>& proto_actions) {
  std::vector<action> actions;
  actions.reserve(static_cast<std::size_t>(proto_actions.size()));
  for (int raw_action : proto_actions) {
    actions.push_back(to_action(static_cast<trading::Action>(raw_action)));
  }
  return actions;
}

} // namespace howling::logical
