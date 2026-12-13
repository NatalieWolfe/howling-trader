#pragma once

#include <chrono>
#include <string_view>

#include "services/mcp/tool_handler.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "json/value.h"

namespace howling::simulation_mcp {

/**
 * @brief Configuration options for `simulate_handler`.
 */
struct simulate_handler_options {
  // Optional gRPC RPC timeout applied per `Simulate` call. Zero disables the
  // per-call deadline.
  std::chrono::milliseconds rpc_timeout = std::chrono::milliseconds::zero();
};

/**
 * @brief MCP tool handler for `simulate`.
 *
 * Translates incoming MCP JSON-RPC arguments into a `howling::SimulateRequest`
 * via strict ProtoJSON, invokes `SimulationService::Simulate`, and serializes
 * the `howling::SimulateResponse` back to ProtoJSON.
 *
 * Thread safety: Thread-safe. Holds a non-owning reference to the injected
 * `SimulationService::StubInterface` and creates a fresh `grpc::ClientContext`
 * per `call()`.
 */
class simulate_handler final : public mcp::tool_handler {
public:
  /**
   * @brief Constructs the `simulate` tool handler.
   *
   * @param stub
   *  Simulation gRPC stub interface used to execute `Simulate` RPCs. Must
   *  outlive this handler.
   * @param options
   *  Optional handler configuration such as per-RPC timeout.
   *
   * @throws std::invalid_argument - When `options.rpc_timeout` is negative.
   */
  explicit simulate_handler(
      SimulationService::StubInterface& stub,
      simulate_handler_options options = {});

  [[nodiscard]] std::string_view name() const override;
  [[nodiscard]] std::string_view description() const override;
  [[nodiscard]] Json::Value input_schema() const override;
  [[nodiscard]] mcp::tool_annotations annotations() const override;
  [[nodiscard]] mcp::tool_result call(const Json::Value& arguments) override;

private:
  SimulationService::StubInterface& _stub;
  simulate_handler_options _options;
};

} // namespace howling::simulation_mcp
