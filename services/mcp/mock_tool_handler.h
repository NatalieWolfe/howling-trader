#pragma once

#include <string_view>

#include "services/mcp/tool_handler.h"
#include "gmock/gmock.h"
#include "json/value.h"

namespace howling::mcp {

class mock_tool_handler : public tool_handler {
public:
  MOCK_METHOD(std::string_view, name, (), (const, override));
  MOCK_METHOD(std::string_view, description, (), (const, override));
  MOCK_METHOD(Json::Value, input_schema, (), (const, override));
  MOCK_METHOD(tool_annotations, annotations, (), (const, override));
  MOCK_METHOD(tool_result, call, (const Json::Value& arguments), (override));
};

} // namespace howling::mcp
