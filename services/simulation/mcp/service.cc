#include "services/simulation/mcp/service.h"

#include <memory>
#include <string>

#include "services/mcp/dispatcher.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "services/simulation/mcp/simulate_handler.h"

namespace howling::simulation_mcp {

simulation_mcp_service::simulation_mcp_service(
    SimulationService::StubInterface& stub)
    : _dispatcher(
          mcp::server_info{
              .name = std::string(SERVER_NAME),
              .version = std::string(SERVER_VERSION)}) {
  _dispatcher.register_tool(std::make_unique<simulate_handler>(stub));
}

} // namespace howling::simulation_mcp
