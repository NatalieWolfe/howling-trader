#include "services/mcp/validation.h"

#include <string>

#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::mcp {
namespace {

TEST(McpValidationTest, ValidatesStandaloneValueTypes) {
  const Json::Value null_value(Json::nullValue);
  const Json::Value bool_value(true);
  const Json::Value int_value(42);
  const Json::Value double_value(3.14);
  const Json::Value string_value("hello");
  const Json::Value object_value(Json::objectValue);
  const Json::Value array_value(Json::arrayValue);

  EXPECT_TRUE(is_null(null_value));
  EXPECT_FALSE(is_null(string_value));

  EXPECT_TRUE(is_bool(bool_value));
  EXPECT_FALSE(is_bool(int_value));

  // Booleans must never be treated as integral or floating-point numbers.
  EXPECT_TRUE(is_integral(int_value));
  EXPECT_FALSE(is_integral(bool_value));
  EXPECT_FALSE(is_integral(double_value));

  EXPECT_TRUE(is_double(double_value));
  EXPECT_TRUE(is_double(int_value));
  EXPECT_FALSE(is_double(bool_value));
  EXPECT_FALSE(is_double(string_value));

  EXPECT_TRUE(is_string(string_value));
  EXPECT_FALSE(is_string(int_value));

  EXPECT_TRUE(is_object(object_value));
  EXPECT_FALSE(is_object(array_value));

  EXPECT_TRUE(is_array(array_value));
  EXPECT_FALSE(is_array(object_value));
}

TEST(McpValidationTest, ValidatesObjectMemberPresenceAndTypes) {
  Json::Value root(Json::objectValue);
  root["null_field"] = Json::nullValue;
  root["bool_field"] = false;
  root["int_field"] = 7;
  root["double_field"] = 2.5;
  root["string_field"] = "value";
  root["object_field"] = Json::Value(Json::objectValue);
  root["array_field"] = Json::Value(Json::arrayValue);

  EXPECT_TRUE(has_member(root, "null_field"));
  EXPECT_FALSE(has_member(root, "missing"));
  EXPECT_NE(find_member(root, "string_field"), nullptr);
  EXPECT_EQ(find_member(root, "missing"), nullptr);

  EXPECT_TRUE(is_null(root, "null_field"));
  EXPECT_FALSE(is_null(root, "missing"));
  EXPECT_FALSE(is_null(root, "string_field"));

  EXPECT_TRUE(is_bool(root, "bool_field"));
  EXPECT_FALSE(is_bool(root, "int_field"));
  EXPECT_FALSE(is_bool(root, "missing"));

  EXPECT_TRUE(is_integral(root, "int_field"));
  EXPECT_FALSE(is_integral(root, "bool_field"));
  EXPECT_FALSE(is_integral(root, "double_field"));

  EXPECT_TRUE(is_double(root, "double_field"));
  EXPECT_TRUE(is_double(root, "int_field"));
  EXPECT_FALSE(is_double(root, "bool_field"));

  EXPECT_TRUE(is_string(root, "string_field"));
  EXPECT_FALSE(is_string(root, "int_field"));
  EXPECT_FALSE(is_string(root, "missing"));

  EXPECT_TRUE(is_object(root, "object_field"));
  EXPECT_FALSE(is_object(root, "array_field"));
  EXPECT_FALSE(is_object(root, "missing"));

  EXPECT_TRUE(is_array(root, "array_field"));
  EXPECT_FALSE(is_array(root, "object_field"));
  EXPECT_FALSE(is_array(root, "missing"));
}

TEST(McpValidationTest, MemberHelpersReturnFalseForNonObjectValues) {
  const Json::Value array_value(Json::arrayValue);
  const Json::Value string_value("not an object");
  const Json::Value null_value(Json::nullValue);

  EXPECT_FALSE(has_member(array_value, "key"));
  EXPECT_EQ(find_member(string_value, "key"), nullptr);
  EXPECT_FALSE(is_null(null_value, "key"));
  EXPECT_FALSE(is_string(array_value, "key"));
  EXPECT_FALSE(is_object(string_value, "key"));
  EXPECT_FALSE(is_array(null_value, "key"));
}

} // namespace
} // namespace howling::mcp
