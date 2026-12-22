#include "services/mcp/dispatcher.h"

#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "services/mcp/resource_handler.h"
#include "services/mcp/tool_handler.h"
#include "services/mcp/validation.h"
#include "strings/json.h"
#include "json/value.h"

namespace howling::mcp {
namespace {

const Json::Value& null_json_value() {
  static const Json::Value VALUE(Json::nullValue);
  return VALUE;
}

const Json::Value& empty_json_object() {
  static const Json::Value VALUE(Json::objectValue);
  return VALUE;
}

Json::Value make_result_response(const Json::Value& id, Json::Value result) {
  Json::Value response(Json::objectValue);
  response["jsonrpc"] = "2.0";
  response["id"] = id;
  response["result"] = std::move(result);
  return response;
}

Json::Value make_error_response(
    const Json::Value& id,
    int code,
    std::string_view message,
    std::optional<Json::Value> data = std::nullopt) {
  Json::Value error(Json::objectValue);
  error["code"] = code;
  error["message"] = std::string(message);
  if (data) error["data"] = std::move(*data);

  Json::Value response(Json::objectValue);
  response["jsonrpc"] = "2.0";
  response["id"] = id;
  response["error"] = std::move(error);
  return response;
}

bool is_valid_jsonrpc_id(const Json::Value& id) {
  return is_string(id) || is_integral(id) || is_null(id);
}

// Returns true if the message is a valid JSON-RPC 2.0 response object sent by a
// client (has "id", no "method", and exactly one of "result" or "error"). Per
// the MCP 2025-03-26 Streamable HTTP specification, client responses are
// accepted with no response body (HTTP 202 Accepted).
bool is_client_response(const Json::Value& request, bool has_id) {
  return has_id && !has_member(request, "method") &&
      (has_member(request, "result") != has_member(request, "error"));
}

// Wraps a text tool result in an MCP CallToolResult payload. Only text content
// items are currently emitted (MCP also defines image, audio, and embedded
// resource content items, which are not yet needed).
Json::Value make_tool_call_result(std::string_view text, bool is_ok) {
  Json::Value text_item(Json::objectValue);
  text_item["type"] = "text";
  text_item["text"] = std::string(text);

  Json::Value content(Json::arrayValue);
  content.append(std::move(text_item));

  Json::Value result(Json::objectValue);
  result["content"] = std::move(content);
  result["isError"] = !is_ok;
  return result;
}

} // namespace

mcp_dispatcher::mcp_dispatcher(server_info info)
    : _server_info(std::move(info)) {
  if (_server_info.name.empty()) {
    throw std::invalid_argument("Server name must not be empty.");
  }
  if (_server_info.version.empty()) {
    throw std::invalid_argument("Server version must not be empty.");
  }
}

void mcp_dispatcher::register_tool(std::unique_ptr<tool_handler> handler) {
  if (!handler) {
    throw std::invalid_argument("Tool handler must not be null.");
  }
  const std::string name(handler->name());
  if (name.empty()) {
    throw std::invalid_argument("Tool handler name must not be empty.");
  }
  _tools.reserve(_tools.size() + 1);
  auto [itr, inserted] = _tool_index.try_emplace(name, handler.get());
  if (!inserted) {
    throw std::invalid_argument("Duplicate tool handler name: " + name);
  }
  _tools.push_back(std::move(handler));
}

void mcp_dispatcher::register_resource(
    std::unique_ptr<resource_handler> handler) {
  if (!handler) {
    throw std::invalid_argument("Resource handler must not be null.");
  }
  const std::string uri(handler->uri());
  if (uri.empty()) {
    throw std::invalid_argument("Resource handler URI must not be empty.");
  }
  if (handler->name().empty()) {
    throw std::invalid_argument("Resource handler name must not be empty.");
  }
  _resources.reserve(_resources.size() + 1);
  auto [itr, inserted] = _resource_index.try_emplace(uri, handler.get());
  if (!inserted) {
    throw std::invalid_argument("Duplicate resource handler URI: " + uri);
  }
  _resources.push_back(std::move(handler));
}

dispatch_result mcp_dispatcher::dispatch(std::string_view raw_json) const {
  Json::Value parsed;
  try {
    parsed = to_json(raw_json);
  } catch (const std::exception& error) {
    return dispatch_result{
        .response = make_error_response(
            Json::nullValue, JSONRPC_PARSE_ERROR, error.what())};
  }

  if (!parsed.isArray()) return dispatch_request(parsed);

  if (parsed.empty()) {
    return dispatch_result{
        .response = make_error_response(
            Json::nullValue,
            JSONRPC_INVALID_REQUEST,
            "Batch request must not be empty.")};
  }

  Json::Value responses(Json::arrayValue);
  for (const Json::Value& item : parsed) {
    dispatch_result item_result = dispatch_request(item);
    if (item_result.has_response()) {
      responses.append(std::move(*item_result.response));
    }
  }
  if (responses.empty()) return dispatch_result{};
  return dispatch_result{.response = std::move(responses)};
}

dispatch_result
mcp_dispatcher::dispatch_request(const Json::Value& request) const {
  if (!is_object(request)) {
    return dispatch_result{
        .response = make_error_response(
            Json::nullValue,
            JSONRPC_INVALID_REQUEST,
            "Request must be a JSON object.")};
  }

  const Json::Value* id_field = find_member(request, "id");
  const bool has_id = id_field != nullptr;
  const Json::Value& id = has_id ? *id_field : null_json_value();
  if (has_id && !is_valid_jsonrpc_id(id)) {
    return dispatch_result{
        .response = make_error_response(
            Json::nullValue,
            JSONRPC_INVALID_REQUEST,
            "Request id must be a string, integer, or null.")};
  }

  if (!is_string(request, "jsonrpc") ||
      request["jsonrpc"].asString() != "2.0") {
    return dispatch_result{
        .response = make_error_response(
            id, JSONRPC_INVALID_REQUEST, "Field 'jsonrpc' must be \"2.0\".")};
  }

  // Returning an empty dispatch_result signals "accepted with no response body"
  // (HTTP 202 Accepted) for client responses and notifications.
  if (is_client_response(request, has_id)) return dispatch_result{};

  if (!is_string(request, "method")) {
    return dispatch_result{
        .response = make_error_response(
            id, JSONRPC_INVALID_REQUEST, "Field 'method' must be a string.")};
  }

  // Any valid JSON-RPC 2.0 message without an "id" member is a notification.
  if (!has_id) return dispatch_result{};

  const Json::Value* params_field = find_member(request, "params");
  const Json::Value& params =
      (params_field != nullptr && !is_null(*params_field))
      ? *params_field
      : empty_json_object();
  if (!is_object(params)) {
    return dispatch_result{
        .response = make_error_response(
            id, JSONRPC_INVALID_PARAMS, "Field 'params' must be an object.")};
  }

  return _dispatch_method(id, request["method"].asString(), params);
}

dispatch_result mcp_dispatcher::_dispatch_method(
    const Json::Value& id,
    std::string_view method,
    const Json::Value& params) const {
  try {
    if (method == "initialize") {
      return dispatch_result{
          .response = make_result_response(id, _handle_initialize())};
    }
    if (method == "ping") {
      return dispatch_result{
          .response = make_result_response(id, Json::Value(Json::objectValue))};
    }
    if (method == "tools/list") {
      return dispatch_result{
          .response = make_result_response(id, _handle_tools_list())};
    }
    if (method == "tools/call") {
      return dispatch_result{.response = _handle_tools_call(id, params)};
    }
    if (method == "resources/list") {
      return dispatch_result{
          .response = make_result_response(id, _handle_resources_list())};
    }
    if (method == "resources/read") {
      return dispatch_result{.response = _handle_resources_read(id, params)};
    }
  } catch (const std::exception& error) {
    return dispatch_result{
        .response =
            make_error_response(id, JSONRPC_INTERNAL_ERROR, error.what())};
  } catch (...) {
    return dispatch_result{
        .response = make_error_response(
            id, JSONRPC_INTERNAL_ERROR, "Internal server error.")};
  }

  return dispatch_result{
      .response = make_error_response(
          id,
          JSONRPC_METHOD_NOT_FOUND,
          "Method not found: " + std::string(method))};
}

Json::Value mcp_dispatcher::_handle_initialize() const {
  Json::Value capabilities(Json::objectValue);
  capabilities["tools"] = Json::Value(Json::objectValue);
  capabilities["resources"] = Json::Value(Json::objectValue);

  Json::Value info(Json::objectValue);
  info["name"] = _server_info.name;
  info["version"] = _server_info.version;

  Json::Value result(Json::objectValue);
  result["protocolVersion"] = std::string(MCP_PROTOCOL_VERSION);
  result["capabilities"] = std::move(capabilities);
  result["serverInfo"] = std::move(info);
  if (!_server_info.instructions.empty()) {
    result["instructions"] = _server_info.instructions;
  }
  return result;
}

Json::Value mcp_dispatcher::_handle_tools_list() const {
  Json::Value tools(Json::arrayValue);
  for (const std::unique_ptr<tool_handler>& handler : _tools) {
    Json::Value entry(Json::objectValue);
    entry["name"] = std::string(handler->name());
    entry["description"] = std::string(handler->description());
    entry["inputSchema"] = handler->input_schema();
    Json::Value annotations = handler->annotations().to_json();
    if (!annotations.empty()) entry["annotations"] = std::move(annotations);
    tools.append(std::move(entry));
  }

  Json::Value result(Json::objectValue);
  result["tools"] = std::move(tools);
  return result;
}

Json::Value mcp_dispatcher::_handle_tools_call(
    const Json::Value& id, const Json::Value& params) const {
  if (!is_string(params, "name")) {
    return make_error_response(
        id, JSONRPC_INVALID_PARAMS, "Missing or invalid tool 'name'.");
  }

  const std::string tool_name = params["name"].asString();
  auto itr = _tool_index.find(tool_name);
  if (itr == _tool_index.end()) {
    return make_error_response(
        id, JSONRPC_INVALID_PARAMS, "Unknown tool: " + tool_name);
  }

  const Json::Value* arguments_field = find_member(params, "arguments");
  const Json::Value& arguments =
      (arguments_field != nullptr && !is_null(*arguments_field))
      ? *arguments_field
      : empty_json_object();
  if (!is_object(arguments)) {
    return make_error_response(
        id, JSONRPC_INVALID_PARAMS, "Tool 'arguments' must be an object.");
  }

  try {
    const tool_result result = itr->second->call(arguments);
    return make_result_response(
        id, make_tool_call_result(result.text, result.is_ok));
  } catch (const std::exception& error) {
    return make_result_response(
        id, make_tool_call_result(error.what(), /*is_ok=*/false));
  } catch (...) {
    return make_result_response(
        id, make_tool_call_result("Unknown tool error.", /*is_ok=*/false));
  }
}

Json::Value mcp_dispatcher::_handle_resources_list() const {
  Json::Value resources(Json::arrayValue);
  for (const std::unique_ptr<resource_handler>& handler : _resources) {
    Json::Value entry(Json::objectValue);
    entry["uri"] = std::string(handler->uri());
    entry["name"] = std::string(handler->name());
    entry["description"] = std::string(handler->description());
    entry["mimeType"] = std::string(handler->mime_type());
    resources.append(std::move(entry));
  }

  Json::Value result(Json::objectValue);
  result["resources"] = std::move(resources);
  return result;
}

Json::Value mcp_dispatcher::_handle_resources_read(
    const Json::Value& id, const Json::Value& params) const {
  if (!is_string(params, "uri")) {
    return make_error_response(
        id, JSONRPC_INVALID_PARAMS, "Missing or invalid resource 'uri'.");
  }

  const std::string resource_uri = params["uri"].asString();
  auto itr = _resource_index.find(resource_uri);
  if (itr == _resource_index.end()) {
    Json::Value data(Json::objectValue);
    data["uri"] = resource_uri;
    return make_error_response(
        id,
        MCP_RESOURCE_NOT_FOUND,
        "Resource not found: " + resource_uri,
        std::move(data));
  }

  try {
    const std::string text = itr->second->read();
    Json::Value item(Json::objectValue);
    item["uri"] = std::string(itr->second->uri());
    item["mimeType"] = std::string(itr->second->mime_type());
    item["text"] = text;

    Json::Value contents(Json::arrayValue);
    contents.append(std::move(item));

    Json::Value result(Json::objectValue);
    result["contents"] = std::move(contents);
    return make_result_response(id, std::move(result));
  } catch (const std::exception& error) {
    return make_error_response(id, JSONRPC_INTERNAL_ERROR, error.what());
  } catch (...) {
    return make_error_response(
        id, JSONRPC_INTERNAL_ERROR, "Unknown resource error.");
  }
}

} // namespace howling::mcp
