#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "services/mcp/resource_handler.h"
#include "services/mcp/tool_handler.h"
#include "json/value.h"

namespace howling::mcp {

inline constexpr std::string_view MCP_PROTOCOL_VERSION = "2025-03-26";

// Standard JSON-RPC 2.0 error codes defined in Section 5.1 of the
// specification: https://www.jsonrpc.org/specification#error_object
inline constexpr int JSONRPC_PARSE_ERROR = -32700;
inline constexpr int JSONRPC_INVALID_REQUEST = -32600;
inline constexpr int JSONRPC_METHOD_NOT_FOUND = -32601;
inline constexpr int JSONRPC_INVALID_PARAMS = -32602;
inline constexpr int JSONRPC_INTERNAL_ERROR = -32603;

// MCP 2025-03-26 server-defined error code for missing resources:
// https://modelcontextprotocol.io/specification/2025-03-26/server/resources#error-handling
inline constexpr int MCP_RESOURCE_NOT_FOUND = -32002;

/**
 * @brief Metadata reported in the MCP `initialize` response.
 */
struct server_info {
  std::string name;
  std::string version;
  /**
   * @brief Optional usage instructions returned as top-level `instructions` in
   * the MCP `initialize` result. Omitted when empty.
   */
  std::string instructions;
};

/**
 * @brief Outcome of dispatching a JSON-RPC 2.0 message or batch.
 *
 * When `response` is `std::nullopt`, no JSON-RPC response body should be sent
 * (for example, notifications, client responses, or batches containing only
 * notifications and client responses).
 */
struct dispatch_result {
  std::optional<Json::Value> response;

  /**
   * @brief Returns true when a JSON-RPC response payload should be sent.
   */
  [[nodiscard]] bool has_response() const { return response.has_value(); }
};

/**
 * @brief Registry and JSON-RPC 2.0 dispatcher for MCP `2025-03-26`.
 *
 * Thread safety: `register_tool()` and `register_resource()` are not
 * thread-safe and must complete before concurrent `dispatch()`,
 * `dispatch_request()`, or metadata accessor calls begin. Once registration is
 * complete, `dispatch()`, `dispatch_request()`, `info()`, `tool_count()`, and
 * `resource_count()` are thread-safe provided that all registered
 * `tool_handler` and `resource_handler` instances are thread-safe.
 */
class mcp_dispatcher {
public:
  /**
   * @brief Constructs a dispatcher with the given server identity.
   *
   * @param info
   *  Server name, version, and optional usage instructions reported during
   *  `initialize`. `name` and `version` must be non-empty.
   *
   * @throws std::invalid_argument - When `info.name` or `info.version` is
   * empty.
   */
  explicit mcp_dispatcher(server_info info);

  mcp_dispatcher(const mcp_dispatcher&) = delete;
  mcp_dispatcher& operator=(const mcp_dispatcher&) = delete;
  mcp_dispatcher(mcp_dispatcher&&) = default;
  mcp_dispatcher& operator=(mcp_dispatcher&&) = default;

  /**
   * @brief Registers a tool handler by its unique name.
   *
   * @param handler The tool handler to take ownership of.
   *
   * @throws std::invalid_argument - When `handler` is null, its name is empty,
   *  or a tool with the same name is already registered.
   */
  void register_tool(std::unique_ptr<tool_handler> handler);

  /**
   * @brief Registers a resource handler by its unique URI.
   *
   * @param handler The resource handler to take ownership of.
   *
   * @throws std::invalid_argument - When `handler` is null, its URI or name is
   *  empty, or a resource with the same URI is already registered.
   */
  void register_resource(std::unique_ptr<resource_handler> handler);

  /**
   * @brief Returns the configured server metadata.
   */
  [[nodiscard]] const server_info& info() const { return _server_info; }

  /**
   * @brief Returns the number of registered tool handlers.
   */
  [[nodiscard]] std::size_t tool_count() const { return _tools.size(); }

  /**
   * @brief Returns the number of registered resource handlers.
   */
  [[nodiscard]] std::size_t resource_count() const { return _resources.size(); }

  /**
   * @brief Parses and dispatches a raw JSON-RPC 2.0 payload or batch array.
   */
  [[nodiscard]] dispatch_result dispatch(std::string_view raw_json) const;

  /**
   * @brief Dispatches a single parsed JSON-RPC 2.0 message object.
   */
  [[nodiscard]] dispatch_result
  dispatch_request(const Json::Value& request) const;

private:
  [[nodiscard]] dispatch_result _dispatch_method(
      const Json::Value& id,
      std::string_view method,
      const Json::Value& params) const;
  [[nodiscard]] Json::Value _handle_initialize() const;
  [[nodiscard]] Json::Value _handle_tools_list() const;
  [[nodiscard]] Json::Value
  _handle_tools_call(const Json::Value& id, const Json::Value& params) const;
  [[nodiscard]] Json::Value _handle_resources_list() const;
  [[nodiscard]] Json::Value _handle_resources_read(
      const Json::Value& id, const Json::Value& params) const;

  server_info _server_info;
  std::vector<std::unique_ptr<tool_handler>> _tools;
  std::unordered_map<std::string, tool_handler*> _tool_index;
  std::vector<std::unique_ptr<resource_handler>> _resources;
  std::unordered_map<std::string, resource_handler*> _resource_index;
};

} // namespace howling::mcp
