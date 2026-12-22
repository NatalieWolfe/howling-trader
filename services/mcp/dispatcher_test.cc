#include "services/mcp/dispatcher.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "services/mcp/mock_resource_handler.h"
#include "services/mcp/mock_tool_handler.h"
#include "services/mcp/tool_handler.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/forwards.h"
#include "json/value.h"

namespace howling::mcp {
namespace {

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::Throw;

Json::Value make_simple_schema() {
  Json::Value schema(Json::objectValue);
  schema["type"] = "object";
  return schema;
}

std::unique_ptr<NiceMock<mock_tool_handler>> make_mock_tool(
    std::string_view name,
    std::string_view description = "Test tool.",
    tool_annotations annotations = {}) {
  auto handler = std::make_unique<NiceMock<mock_tool_handler>>();
  ON_CALL(*handler, name()).WillByDefault(Return(name));
  ON_CALL(*handler, description()).WillByDefault(Return(description));
  ON_CALL(*handler, input_schema()).WillByDefault(Return(make_simple_schema()));
  ON_CALL(*handler, annotations()).WillByDefault(Return(annotations));
  ON_CALL(*handler, call(_)).WillByDefault(Return(tool_result::ok("ok")));
  return handler;
}

std::unique_ptr<NiceMock<mock_resource_handler>> make_mock_resource(
    std::string_view uri,
    std::string_view name,
    std::string_view description = "Test resource.",
    std::string_view mime_type = "text/plain",
    std::string content = "") {
  auto handler = std::make_unique<NiceMock<mock_resource_handler>>();
  ON_CALL(*handler, uri()).WillByDefault(Return(uri));
  ON_CALL(*handler, name()).WillByDefault(Return(name));
  ON_CALL(*handler, description()).WillByDefault(Return(description));
  ON_CALL(*handler, mime_type()).WillByDefault(Return(mime_type));
  ON_CALL(*handler, read()).WillByDefault(Return(std::move(content)));
  return handler;
}

class McpDispatcherTest : public ::testing::Test {
protected:
  mcp_dispatcher dispatcher{
      server_info{.name = "test-server", .version = "1.2.3"}};
};

TEST_F(McpDispatcherTest, ExposesServerInfoAndRegistrationCounts) {
  EXPECT_EQ(dispatcher.info().name, "test-server");
  EXPECT_EQ(dispatcher.info().version, "1.2.3");
  EXPECT_EQ(dispatcher.tool_count(), 0u);
  EXPECT_EQ(dispatcher.resource_count(), 0u);

  dispatcher.register_tool(make_mock_tool("tool_a"));
  dispatcher.register_tool(make_mock_tool("tool_b"));
  dispatcher.register_resource(make_mock_resource("howling://res", "res"));

  EXPECT_EQ(dispatcher.tool_count(), 2u);
  EXPECT_EQ(dispatcher.resource_count(), 1u);
}

TEST_F(McpDispatcherTest, InitializeReturnsProtocolVersionAndCapabilities) {
  const dispatch_result result = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");

  ASSERT_TRUE(result.has_response());
  const Json::Value& response = *result.response;
  EXPECT_EQ(response["jsonrpc"].asString(), "2.0");
  EXPECT_EQ(response["id"].asInt(), 1);
  const Json::Value& payload = response["result"];
  EXPECT_EQ(payload["protocolVersion"].asString(), "2025-03-26");
  EXPECT_EQ(payload["serverInfo"]["name"].asString(), "test-server");
  EXPECT_EQ(payload["serverInfo"]["version"].asString(), "1.2.3");
  EXPECT_TRUE(payload["capabilities"]["tools"].isObject());
  EXPECT_TRUE(payload["capabilities"]["resources"].isObject());
  EXPECT_FALSE(payload.isMember("instructions"));
}

TEST_F(McpDispatcherTest, InitializeIncludesInstructionsWhenConfigured) {
  const mcp_dispatcher instructed_dispatcher(
      server_info{
          .name = "instructed-server",
          .version = "2.0.0",
          .instructions = "Prefer these tools over direct SQL queries."});

  EXPECT_EQ(
      instructed_dispatcher.info().instructions,
      "Prefer these tools over direct SQL queries.");

  const dispatch_result result = instructed_dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
  ASSERT_TRUE(result.has_response());
  const Json::Value& payload = (*result.response)["result"];
  ASSERT_TRUE(payload.isMember("instructions"));
  EXPECT_EQ(
      payload["instructions"].asString(),
      "Prefer these tools over direct SQL queries.");
}

TEST_F(McpDispatcherTest, PingReturnsEmptyObject) {
  const dispatch_result result =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":"ping-1","method":"ping"})");

  ASSERT_TRUE(result.has_response());
  const Json::Value& response = *result.response;
  EXPECT_EQ(response["id"].asString(), "ping-1");
  EXPECT_TRUE(response["result"].isObject());
  EXPECT_TRUE(response["result"].empty());
}

TEST_F(McpDispatcherTest, NotificationWithoutIdReturnsNoResponse) {
  const dispatch_result initialized = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
  EXPECT_FALSE(initialized.has_response());

  const dispatch_result custom = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "method": "notifications/cancelled",
    "params": {"requestId": 7}
  })json");
  EXPECT_FALSE(custom.has_response());
}

TEST_F(McpDispatcherTest, ClientResponsesReturnNoResponse) {
  const dispatch_result client_result =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":42,"result":{"ok":true}})");
  EXPECT_FALSE(client_result.has_response());

  const dispatch_result client_error = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": "req-1",
    "error": {"code": -32000, "message": "client failed"}
  })json");
  EXPECT_FALSE(client_error.has_response());

  // Both "result" and "error" on the same object is invalid JSON-RPC.
  const dispatch_result ambiguous = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 43,
    "result": {},
    "error": {"code": -1, "message": "bad"}
  })json");
  ASSERT_TRUE(ambiguous.has_response());
  EXPECT_EQ(
      (*ambiguous.response)["error"]["code"].asInt(), JSONRPC_INVALID_REQUEST);
}

TEST_F(McpDispatcherTest, BatchRequestsSupportMixedNotificationsAndErrors) {
  const dispatch_result empty_batch = dispatcher.dispatch("[]");
  ASSERT_TRUE(empty_batch.has_response());
  EXPECT_TRUE(empty_batch.response->isObject());
  EXPECT_EQ(
      (*empty_batch.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_REQUEST);

  const dispatch_result all_notifications = dispatcher.dispatch(R"json([
    {"jsonrpc": "2.0", "method": "notifications/initialized"},
    {"jsonrpc": "2.0", "id": 9, "result": {}}
  ])json");
  EXPECT_FALSE(all_notifications.has_response());

  const dispatch_result mixed_batch = dispatcher.dispatch(R"json([
    {"jsonrpc": "2.0", "id": 1, "method": "ping"},
    {"jsonrpc": "2.0", "method": "notifications/initialized"},
    {"jsonrpc": "2.0", "id": 2, "method": "unknown/method"}
  ])json");
  ASSERT_TRUE(mixed_batch.has_response());
  ASSERT_TRUE(mixed_batch.response->isArray());
  ASSERT_EQ(mixed_batch.response->size(), 2u);
  EXPECT_EQ((*mixed_batch.response)[0]["id"].asInt(), 1);
  EXPECT_TRUE((*mixed_batch.response)[0]["result"].isObject());
  EXPECT_EQ((*mixed_batch.response)[1]["id"].asInt(), 2);
  EXPECT_EQ(
      (*mixed_batch.response)[1]["error"]["code"].asInt(),
      JSONRPC_METHOD_NOT_FOUND);

  const dispatch_result invalid_elements = dispatcher.dispatch("[1, 2, 3]");
  ASSERT_TRUE(invalid_elements.has_response());
  ASSERT_TRUE(invalid_elements.response->isArray());
  ASSERT_EQ(invalid_elements.response->size(), 3u);
  for (Json::ArrayIndex index = 0; index < 3; ++index) {
    EXPECT_EQ(
        (*invalid_elements.response)[index]["error"]["code"].asInt(),
        JSONRPC_INVALID_REQUEST);
    EXPECT_TRUE((*invalid_elements.response)[index]["id"].isNull());
  }
}

TEST_F(
    McpDispatcherTest,
    ToolsListReturnsRegisteredMetadataAndOmitsEmptyAnnotations) {
  tool_annotations annotations;
  annotations.read_only_hint = true;
  annotations.destructive_hint = false;
  annotations.idempotent_hint = true;
  annotations.open_world_hint = false;

  dispatcher.register_tool(
      make_mock_tool("echo", "Echoes input text.", annotations));
  dispatcher.register_tool(
      make_mock_tool("plain", "Tool without annotations."));

  const dispatch_result result =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");

  ASSERT_TRUE(result.has_response());
  const Json::Value& tools = (*result.response)["result"]["tools"];
  ASSERT_EQ(tools.size(), 2u);
  EXPECT_EQ(tools[0]["name"].asString(), "echo");
  EXPECT_EQ(tools[0]["description"].asString(), "Echoes input text.");
  EXPECT_EQ(tools[0]["inputSchema"]["type"].asString(), "object");
  ASSERT_TRUE(tools[0].isMember("annotations"));
  EXPECT_TRUE(tools[0]["annotations"]["readOnlyHint"].asBool());
  EXPECT_FALSE(tools[0]["annotations"]["destructiveHint"].asBool());
  EXPECT_TRUE(tools[0]["annotations"]["idempotentHint"].asBool());
  EXPECT_FALSE(tools[0]["annotations"]["openWorldHint"].asBool());

  EXPECT_EQ(tools[1]["name"].asString(), "plain");
  EXPECT_FALSE(tools[1].isMember("annotations"));
}

TEST_F(McpDispatcherTest, ToolsListCatchesHandlerExceptions) {
  auto handler = make_mock_tool("broken_schema", "Throws on schema.");
  ON_CALL(*handler, input_schema())
      .WillByDefault(Throw(std::runtime_error("schema failure")));
  dispatcher.register_tool(std::move(handler));

  const dispatch_result result =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":20,"method":"tools/list"})");
  ASSERT_TRUE(result.has_response());
  EXPECT_EQ(
      (*result.response)["error"]["code"].asInt(), JSONRPC_INTERNAL_ERROR);
  EXPECT_EQ(
      (*result.response)["error"]["message"].asString(), "schema failure");
}

TEST_F(McpDispatcherTest, ToolsCallReturnsSuccessContent) {
  auto handler = make_mock_tool("greet", "Greets a caller.");
  ON_CALL(*handler, call(_)).WillByDefault([](const Json::Value& arguments) {
    return tool_result::ok("Hello, " + arguments["name"].asString());
  });
  dispatcher.register_tool(std::move(handler));

  const dispatch_result result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 3,
    "method": "tools/call",
    "params": {
      "name": "greet",
      "arguments": {"name": "wolf"}
    }
  })json");

  ASSERT_TRUE(result.has_response());
  const Json::Value& payload = (*result.response)["result"];
  EXPECT_FALSE(payload["isError"].asBool());
  ASSERT_EQ(payload["content"].size(), 1u);
  EXPECT_EQ(payload["content"][0]["type"].asString(), "text");
  EXPECT_EQ(payload["content"][0]["text"].asString(), "Hello, wolf");
}

TEST_F(McpDispatcherTest, ToolsCallReturnsIsErrorOnErrorResultAndExceptions) {
  auto error_handler = make_mock_tool("returns_error", "Returns error result.");
  ON_CALL(*error_handler, call(_))
      .WillByDefault(Return(tool_result::error("bad input")));
  dispatcher.register_tool(std::move(error_handler));

  auto tool_error_handler =
      make_mock_tool("throws_tool_error", "Throws tool_error.");
  ON_CALL(*tool_error_handler, call(_))
      .WillByDefault(Throw(tool_error("symbol not found")));
  dispatcher.register_tool(std::move(tool_error_handler));

  auto invalid_arg_handler =
      make_mock_tool("throws_invalid_argument", "Throws invalid_argument.");
  ON_CALL(*invalid_arg_handler, call(_))
      .WillByDefault(Throw(std::invalid_argument("limit must be positive")));
  dispatcher.register_tool(std::move(invalid_arg_handler));

  const dispatch_result error_result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 4,
    "method": "tools/call",
    "params": {"name": "returns_error"}
  })json");
  ASSERT_TRUE(error_result.has_response());
  EXPECT_TRUE((*error_result.response)["result"]["isError"].asBool());
  EXPECT_EQ(
      (*error_result.response)["result"]["content"][0]["text"].asString(),
      "bad input");

  const dispatch_result tool_error_result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 5,
    "method": "tools/call",
    "params": {"name": "throws_tool_error"}
  })json");
  ASSERT_TRUE(tool_error_result.has_response());
  EXPECT_TRUE((*tool_error_result.response)["result"]["isError"].asBool());
  EXPECT_EQ(
      (*tool_error_result.response)["result"]["content"][0]["text"].asString(),
      "symbol not found");

  const dispatch_result invalid_argument_result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 6,
    "method": "tools/call",
    "params": {"name": "throws_invalid_argument"}
  })json");
  ASSERT_TRUE(invalid_argument_result.has_response());
  EXPECT_TRUE(
      (*invalid_argument_result.response)["result"]["isError"].asBool());
  EXPECT_EQ(
      (*invalid_argument_result.response)["result"]["content"][0]["text"]
          .asString(),
      "limit must be positive");
}

TEST_F(McpDispatcherTest, ToolsCallUnknownToolReturnsInvalidParams) {
  const dispatch_result result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 7,
    "method": "tools/call",
    "params": {"name": "missing"}
  })json");

  ASSERT_TRUE(result.has_response());
  EXPECT_EQ(
      (*result.response)["error"]["code"].asInt(), JSONRPC_INVALID_PARAMS);
}

TEST_F(McpDispatcherTest, ToolsCallInvalidParamsReturnsInvalidParams) {
  dispatcher.register_tool(make_mock_tool("echo", "Echoes input."));

  const dispatch_result missing_name = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{}})");
  ASSERT_TRUE(missing_name.has_response());
  EXPECT_EQ(
      (*missing_name.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_PARAMS);

  const dispatch_result invalid_arguments = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 9,
    "method": "tools/call",
    "params": {"name": "echo", "arguments": [1, 2, 3]}
  })json");
  ASSERT_TRUE(invalid_arguments.has_response());
  EXPECT_EQ(
      (*invalid_arguments.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_PARAMS);
}

TEST_F(McpDispatcherTest, ResourcesListAndReadReturnRegisteredResource) {
  dispatcher.register_resource(make_mock_resource(
      "howling://symbols",
      "Symbols",
      "Available trading symbols.",
      "application/json",
      R"({"symbols":["AAPL","SPY"]})"));

  const dispatch_result list_result = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":10,"method":"resources/list"})");
  ASSERT_TRUE(list_result.has_response());
  const Json::Value& resources = (*list_result.response)["result"]["resources"];
  ASSERT_EQ(resources.size(), 1u);
  EXPECT_EQ(resources[0]["uri"].asString(), "howling://symbols");
  EXPECT_EQ(resources[0]["name"].asString(), "Symbols");
  EXPECT_EQ(
      resources[0]["description"].asString(), "Available trading symbols.");
  EXPECT_EQ(resources[0]["mimeType"].asString(), "application/json");

  const dispatch_result read_result = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 11,
    "method": "resources/read",
    "params": {"uri": "howling://symbols"}
  })json");
  ASSERT_TRUE(read_result.has_response());
  const Json::Value& contents = (*read_result.response)["result"]["contents"];
  ASSERT_EQ(contents.size(), 1u);
  EXPECT_EQ(contents[0]["uri"].asString(), "howling://symbols");
  EXPECT_EQ(contents[0]["mimeType"].asString(), "application/json");
  EXPECT_EQ(contents[0]["text"].asString(), R"({"symbols":["AAPL","SPY"]})");
}

TEST_F(McpDispatcherTest, ResourcesListCatchesHandlerExceptions) {
  auto handler = make_mock_resource("howling://broken-list", "BrokenList");
  ON_CALL(*handler, description())
      .WillByDefault(Throw(std::runtime_error("description failure")));
  dispatcher.register_resource(std::move(handler));

  const dispatch_result result = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":21,"method":"resources/list"})");
  ASSERT_TRUE(result.has_response());
  EXPECT_EQ(
      (*result.response)["error"]["code"].asInt(), JSONRPC_INTERNAL_ERROR);
  EXPECT_EQ(
      (*result.response)["error"]["message"].asString(), "description failure");
}

TEST_F(McpDispatcherTest, ResourcesReadErrorsForUnknownUriAndExceptions) {
  auto handler =
      make_mock_resource("howling://broken", "Broken", "Always throws.");
  ON_CALL(*handler, read())
      .WillByDefault(Throw(std::runtime_error("database unavailable")));
  dispatcher.register_resource(std::move(handler));

  const dispatch_result unknown = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 12,
    "method": "resources/read",
    "params": {"uri": "howling://missing"}
  })json");
  ASSERT_TRUE(unknown.has_response());
  EXPECT_EQ(
      (*unknown.response)["error"]["code"].asInt(), MCP_RESOURCE_NOT_FOUND);
  EXPECT_EQ(
      (*unknown.response)["error"]["data"]["uri"].asString(),
      "howling://missing");

  const dispatch_result failed = dispatcher.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 13,
    "method": "resources/read",
    "params": {"uri": "howling://broken"}
  })json");
  ASSERT_TRUE(failed.has_response());
  EXPECT_EQ(
      (*failed.response)["error"]["code"].asInt(), JSONRPC_INTERNAL_ERROR);
  EXPECT_EQ(
      (*failed.response)["error"]["message"].asString(),
      "database unavailable");
}

TEST_F(McpDispatcherTest, ProtocolErrorsReturnStandardJsonRpcCodes) {
  const dispatch_result parse_error = dispatcher.dispatch("{not valid json");
  ASSERT_TRUE(parse_error.has_response());
  EXPECT_EQ(
      (*parse_error.response)["error"]["code"].asInt(), JSONRPC_PARSE_ERROR);
  EXPECT_TRUE((*parse_error.response)["id"].isNull());

  const dispatch_result not_object = dispatcher.dispatch("42");
  ASSERT_TRUE(not_object.has_response());
  EXPECT_EQ(
      (*not_object.response)["error"]["code"].asInt(), JSONRPC_INVALID_REQUEST);

  const dispatch_result wrong_version =
      dispatcher.dispatch(R"({"jsonrpc":"1.0","id":1,"method":"ping"})");
  ASSERT_TRUE(wrong_version.has_response());
  EXPECT_EQ(
      (*wrong_version.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_REQUEST);

  const dispatch_result missing_method =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":1})");
  ASSERT_TRUE(missing_method.has_response());
  EXPECT_EQ(
      (*missing_method.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_REQUEST);

  const dispatch_result invalid_id =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":{},"method":"ping"})");
  ASSERT_TRUE(invalid_id.has_response());
  EXPECT_EQ(
      (*invalid_id.response)["error"]["code"].asInt(), JSONRPC_INVALID_REQUEST);

  const dispatch_result bool_id =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":true,"method":"ping"})");
  ASSERT_TRUE(bool_id.has_response());
  EXPECT_EQ(
      (*bool_id.response)["error"]["code"].asInt(), JSONRPC_INVALID_REQUEST);

  const dispatch_result invalid_params = dispatcher.dispatch(
      R"({"jsonrpc":"2.0","id":2,"method":"ping","params":[1,2]})");
  ASSERT_TRUE(invalid_params.has_response());
  EXPECT_EQ(
      (*invalid_params.response)["error"]["code"].asInt(),
      JSONRPC_INVALID_PARAMS);

  const dispatch_result unknown_method =
      dispatcher.dispatch(R"({"jsonrpc":"2.0","id":99,"method":"foo/bar"})");
  ASSERT_TRUE(unknown_method.has_response());
  EXPECT_EQ(
      (*unknown_method.response)["error"]["code"].asInt(),
      JSONRPC_METHOD_NOT_FOUND);
  EXPECT_EQ((*unknown_method.response)["id"].asInt(), 99);
}

TEST_F(McpDispatcherTest, RegistrationRejectsDuplicatesAndInvalidInputs) {
  EXPECT_THROW(
      mcp_dispatcher(server_info{.name = "", .version = "1.0"}),
      std::invalid_argument);
  EXPECT_THROW(
      mcp_dispatcher(server_info{.name = "server", .version = ""}),
      std::invalid_argument);

  EXPECT_THROW(dispatcher.register_tool(nullptr), std::invalid_argument);
  EXPECT_THROW(dispatcher.register_resource(nullptr), std::invalid_argument);

  EXPECT_THROW(
      dispatcher.register_tool(make_mock_tool("", "Missing name.")),
      std::invalid_argument);

  EXPECT_THROW(
      dispatcher.register_resource(
          make_mock_resource("", "MissingUri", "Missing URI.")),
      std::invalid_argument);

  EXPECT_THROW(
      dispatcher.register_resource(
          make_mock_resource("howling://missing-name", "", "Missing name.")),
      std::invalid_argument);

  dispatcher.register_tool(make_mock_tool("duplicate_tool", "First."));
  EXPECT_THROW(
      dispatcher.register_tool(make_mock_tool("duplicate_tool", "Second.")),
      std::invalid_argument);

  dispatcher.register_resource(make_mock_resource(
      "howling://duplicate", "First", "First.", "text/plain", "a"));
  EXPECT_THROW(
      dispatcher.register_resource(make_mock_resource(
          "howling://duplicate", "Second", "Second.", "text/plain", "b")),
      std::invalid_argument);
}

} // namespace
} // namespace howling::mcp
