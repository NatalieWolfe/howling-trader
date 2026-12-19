#pragma once

#include <vector>

#include "data/analyzer.h"
#include "data/trade.pb.h"
#include "google/protobuf/repeated_field.h"

namespace howling::logical {

/**
 * @brief Converts a proto trading::Action enum to a howling::action.
 *
 * @param proto_action Protobuf trading action value.
 *
 * @throws std::invalid_argument - When @p proto_action is ACTION_UNSPECIFIED or
 *  an unknown enum value.
 *
 * @return Corresponding howling::action enum value.
 */
[[nodiscard]] action to_action(trading::Action proto_action);

/**
 * @brief Converts a repeated proto trading::Action field to a vector.
 *
 * @param proto_actions Repeated protobuf action field.
 *
 * @throws std::invalid_argument - When any element is ACTION_UNSPECIFIED or an
 *  unknown enum value.
 *
 * @return Vector of converted howling::action values.
 */
[[nodiscard]] std::vector<action>
to_actions(const google::protobuf::RepeatedField<int>& proto_actions);

} // namespace howling::logical
