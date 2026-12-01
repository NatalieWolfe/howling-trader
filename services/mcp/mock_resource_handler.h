#pragma once

#include <string>
#include <string_view>

#include "services/mcp/resource_handler.h"
#include "gmock/gmock.h"

namespace howling::mcp {

class mock_resource_handler : public resource_handler {
public:
  MOCK_METHOD(std::string_view, uri, (), (const, override));
  MOCK_METHOD(std::string_view, name, (), (const, override));
  MOCK_METHOD(std::string_view, description, (), (const, override));
  MOCK_METHOD(std::string_view, mime_type, (), (const, override));
  MOCK_METHOD(std::string, read, (), (override));
};

} // namespace howling::mcp
