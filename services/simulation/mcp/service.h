#pragma once

#include <string_view>

#include "services/mcp/dispatcher.h"
#include "services/proto/simulation_service.grpc.pb.h"

namespace howling::simulation_mcp {

inline constexpr std::string_view SERVER_NAME = "howling-simulation-mcp";
inline constexpr std::string_view SERVER_VERSION = "1.0.0";

/**
 * @brief Owns the MCP dispatcher and registers the `simulate` tool handler.
 *
 * Thread safety: Thread-safe after construction. The registered
 * `simulate_handler` is thread-safe and shares the injected
 * `SimulationService::StubInterface`.
 */
class simulation_mcp_service {
public:
  /**
   * @brief Constructs the service and registers the `simulate` tool.
   *
   * @param stub
   *  Simulation gRPC stub interface used by `simulate_handler`. Must outlive
   *  this service instance.
   */
  explicit simulation_mcp_service(SimulationService::StubInterface& stub);

  simulation_mcp_service(const simulation_mcp_service&) = delete;
  simulation_mcp_service& operator=(const simulation_mcp_service&) = delete;

  /**
   * @brief Returns the configured MCP JSON-RPC dispatcher.
   */
  [[nodiscard]] const mcp::mcp_dispatcher& dispatcher() const noexcept {
    return _dispatcher;
  }

  /**
   * @brief Dispatches a raw JSON-RPC 2.0 request payload.
   */
  [[nodiscard]] mcp::dispatch_result dispatch(std::string_view raw_json) const {
    return _dispatcher.dispatch(raw_json);
  }

private:
  mcp::mcp_dispatcher _dispatcher;
};

} // namespace howling::simulation_mcp
