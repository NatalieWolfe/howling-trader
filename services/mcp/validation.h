#pragma once

#include <string_view>

#include "json/value.h"

namespace howling::mcp {

/**
 * @brief Returns true if `value` is a JSON object containing `key`.
 */
[[nodiscard]] bool has_member(const Json::Value& value, std::string_view key);

/**
 * @brief Looks up `key` in a JSON object without allocating a `std::string`.
 *
 * @return Pointer to the member value if `value` is an object containing `key`,
 *  or `nullptr` otherwise.
 */
[[nodiscard]] const Json::Value*
find_member(const Json::Value& value, std::string_view key);

/**
 * @brief Checks the JSON type of `value`, or checks that `object` has member
 * `key` with the expected JSON type.
 */
[[nodiscard]] bool is_null(const Json::Value& value);
[[nodiscard]] bool is_null(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_bool(const Json::Value& value);
[[nodiscard]] bool is_bool(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_integral(const Json::Value& value);
[[nodiscard]] bool is_integral(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_double(const Json::Value& value);
[[nodiscard]] bool is_double(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_string(const Json::Value& value);
[[nodiscard]] bool is_string(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_object(const Json::Value& value);
[[nodiscard]] bool is_object(const Json::Value& object, std::string_view key);

[[nodiscard]] bool is_array(const Json::Value& value);
[[nodiscard]] bool is_array(const Json::Value& object, std::string_view key);

} // namespace howling::mcp
