#include "services/simulation/mcp/simulate_handler.h"

#include <chrono>
#include <stdexcept>
#include <string_view>

#include "services/mcp/tool_handler.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "services/proto/simulation_service.pb.h"
#include "services/proto/simulation_service.schema.pb.h"
#include "json/value.h"

namespace howling::simulation_mcp {

simulate_handler::simulate_handler(
    SimulationService::StubInterface& stub, simulate_handler_options options)
    : _stub(stub), _options(options) {
  if (_options.rpc_timeout < std::chrono::milliseconds::zero()) {
    throw std::invalid_argument("rpc_timeout must not be negative.");
  }
}

std::string_view simulate_handler::name() const {
  return "simulate";
}

std::string_view simulate_handler::description() const {
  return "Run a historical trading simulation for a symbol, analyzer, time "
         "range, and initial balance using ProtoJSON "
         "SimulateRequest/SimulateResponse.";
}

Json::Value simulate_handler::input_schema() const {
  return json_schema<SimulateRequest>();
}

mcp::tool_annotations simulate_handler::annotations() const {
  return mcp::tool_annotations{
      .read_only_hint = true,
      .destructive_hint = false,
      .idempotent_hint = true,
      .open_world_hint = false,
  };
}

mcp::tool_result simulate_handler::call(const Json::Value& /*arguments*/) {
  throw std::logic_error("simulate_handler::call() is not implemented");
}

} // namespace howling::simulation_mcp
