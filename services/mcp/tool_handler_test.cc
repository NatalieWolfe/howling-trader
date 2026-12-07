#include "services/mcp/tool_handler.h"

#include <string>
#include <string_view>

#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::mcp {
namespace {

TEST(ToolHandlerTest, AnnotationsToJsonOmitsUnsetFields) {
  tool_annotations empty;
  Json::Value empty_json = empty.to_json();
  EXPECT_TRUE(empty_json.isObject());
  EXPECT_TRUE(empty_json.empty());

  tool_annotations partial{.read_only_hint = true, .idempotent_hint = false};
  Json::Value partial_json = partial.to_json();
  EXPECT_EQ(partial_json.size(), 2U);
  EXPECT_TRUE(partial_json["readOnlyHint"].asBool());
  EXPECT_FALSE(partial_json["idempotentHint"].asBool());
  EXPECT_FALSE(partial_json.isMember("destructiveHint"));
  EXPECT_FALSE(partial_json.isMember("openWorldHint"));
}

TEST(ToolHandlerTest, AnnotationsToJsonSerializesAllFields) {
  tool_annotations annotations{
      .read_only_hint = true,
      .destructive_hint = false,
      .idempotent_hint = true,
      .open_world_hint = false};
  Json::Value json = annotations.to_json();
  EXPECT_EQ(json.size(), 4U);
  EXPECT_TRUE(json["readOnlyHint"].asBool());
  EXPECT_FALSE(json["destructiveHint"].asBool());
  EXPECT_TRUE(json["idempotentHint"].asBool());
  EXPECT_FALSE(json["openWorldHint"].asBool());
}

TEST(ToolHandlerTest, ToolResultFactoriesSetIsOk) {
  tool_result ok_result = tool_result::ok("hello");
  EXPECT_TRUE(ok_result.is_ok);
  EXPECT_EQ(ok_result.text, "hello");

  tool_result error_result = tool_result::error("boom");
  EXPECT_FALSE(error_result.is_ok);
  EXPECT_EQ(error_result.text, "boom");
}

TEST(ToolHandlerTest, ToolErrorAcceptsStringView) {
  std::string_view message = "invalid argument";
  tool_error error(message);
  EXPECT_EQ(std::string_view(error.what()), message);
}

} // namespace
} // namespace howling::mcp
