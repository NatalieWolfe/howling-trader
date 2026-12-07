#include "services/mcp/validation.h"

#include <string_view>

#include "json/value.h"

namespace howling::mcp {

bool has_member(const Json::Value& value, std::string_view key) {
  return value.isObject() &&
      value.isMember(key.data(), key.data() + key.size());
}

const Json::Value* find_member(const Json::Value& value, std::string_view key) {
  if (!value.isObject()) return nullptr;
  return value.find(key.data(), key.data() + key.size());
}

bool is_null(const Json::Value& value) {
  return value.isNull();
}

bool is_null(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_null(*member);
}

bool is_bool(const Json::Value& value) {
  return value.isBool();
}

bool is_bool(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_bool(*member);
}

bool is_integral(const Json::Value& value) {
  return !value.isBool() && value.isIntegral();
}

bool is_integral(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_integral(*member);
}

bool is_double(const Json::Value& value) {
  return !value.isBool() && value.isDouble();
}

bool is_double(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_double(*member);
}

bool is_string(const Json::Value& value) {
  return value.isString();
}

bool is_string(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_string(*member);
}

bool is_object(const Json::Value& value) {
  return value.isObject();
}

bool is_object(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_object(*member);
}

bool is_array(const Json::Value& value) {
  return value.isArray();
}

bool is_array(const Json::Value& object, std::string_view key) {
  const Json::Value* member = find_member(object, key);
  return member != nullptr && is_array(*member);
}

} // namespace howling::mcp
