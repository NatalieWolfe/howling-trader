#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "data/analyzer.h"
#include "data/trade.pb.h"
#include "google/protobuf/repeated_field.h"

namespace howling::logical {

// Non-empty trading actions ordered to match active_action_index().
inline constexpr std::array<action, 3> ACTIVE_ACTIONS = {
    action::HOLD, action::BUY, action::SELL};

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

/**
 * @brief Returns true if @p act is a recognized `howling::action` enumerator.
 *
 * @param act Action enum value to check.
 *
 * @return True for NO_ACTION, HOLD, BUY, and SELL; false otherwise.
 */
[[nodiscard]] bool is_valid_action(action act);

/**
 * @brief Validates that @p act is a recognized `howling::action` enumerator.
 *
 * @param act     Action enum value to validate.
 * @param context Component or field label included in the error message.
 *
 * @throws std::invalid_argument - When @p act is not a recognized enumerator.
 */
void validate_action(action act, std::string_view context);

/**
 * @brief Maps an active trading action (HOLD, BUY, SELL) to an index in
 * `ACTIVE_ACTIONS`.
 *
 * @param act Action enum value to index.
 *
 * @return Index in `[0, 2]` for HOLD/BUY/SELL, or `std::nullopt` for NO_ACTION
 *  or an unrecognized value.
 */
[[nodiscard]] std::optional<std::size_t> active_action_index(action act);

/**
 * @brief Returns true if @p confidence is finite and within `[0.0, 1.0]`.
 *
 * @param confidence Confidence value to check.
 *
 * @return True when @p confidence is finite and in `[0.0, 1.0]`.
 */
[[nodiscard]] bool is_valid_confidence(double confidence);

/**
 * @brief Validates that @p value is finite and within `[0.0, 1.0]`.
 *
 * @param value      Confidence or threshold value to validate.
 * @param field_name Field label included in the error message.
 *
 * @throws std::invalid_argument - When @p value is non-finite or outside
 *  `[0.0, 1.0]`.
 */
void validate_confidence(double value, std::string_view field_name);

/**
 * @brief Clamps @p confidence to `[0.0, 1.0]`, mapping non-finite values to
 * `0.0`.
 *
 * @param confidence Raw confidence value.
 *
 * @return `0.0` if @p confidence is non-finite, else `std::clamp` to
 *  `[0.0, 1.0]`.
 */
[[nodiscard]] double clamp_confidence(double confidence);

} // namespace howling::logical
