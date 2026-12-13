#include "services/simulation/mcp/simulate_handler.h"

#include <chrono>
#include <format>
#include <stdexcept>
#include <string_view>

#include "grpcpp/client_context.h"
#include "grpcpp/support/status.h"
#include "services/mcp/tool_handler.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "services/proto/simulation_service.jsonrpc.pb.h"
#include "services/proto/simulation_service.pb.h"
#include "services/proto/simulation_service.schema.pb.h"
#include "json/value.h"

namespace howling::simulation_mcp {
namespace {

constexpr std::string_view status_code_name(grpc::StatusCode code) {
  switch (code) {
    case grpc::StatusCode::OK:
      return "OK";
    case grpc::StatusCode::CANCELLED:
      return "CANCELLED";
    case grpc::StatusCode::UNKNOWN:
      return "UNKNOWN";
    case grpc::StatusCode::INVALID_ARGUMENT:
      return "INVALID_ARGUMENT";
    case grpc::StatusCode::DEADLINE_EXCEEDED:
      return "DEADLINE_EXCEEDED";
    case grpc::StatusCode::NOT_FOUND:
      return "NOT_FOUND";
    case grpc::StatusCode::ALREADY_EXISTS:
      return "ALREADY_EXISTS";
    case grpc::StatusCode::PERMISSION_DENIED:
      return "PERMISSION_DENIED";
    case grpc::StatusCode::UNAUTHENTICATED:
      return "UNAUTHENTICATED";
    case grpc::StatusCode::RESOURCE_EXHAUSTED:
      return "RESOURCE_EXHAUSTED";
    case grpc::StatusCode::FAILED_PRECONDITION:
      return "FAILED_PRECONDITION";
    case grpc::StatusCode::ABORTED:
      return "ABORTED";
    case grpc::StatusCode::OUT_OF_RANGE:
      return "OUT_OF_RANGE";
    case grpc::StatusCode::UNIMPLEMENTED:
      return "UNIMPLEMENTED";
    case grpc::StatusCode::INTERNAL:
      return "INTERNAL";
    case grpc::StatusCode::UNAVAILABLE:
      return "UNAVAILABLE";
    case grpc::StatusCode::DATA_LOSS:
      return "DATA_LOSS";
    case grpc::StatusCode::DO_NOT_USE:
      return "DO_NOT_USE";
  }
  return "UNKNOWN";
}

} // namespace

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

mcp::tool_result simulate_handler::call(const Json::Value& arguments) {
  SimulateRequest request;
  try {
    request = from_json<SimulateRequest>(arguments);
  } catch (const std::invalid_argument& error) {
    throw mcp::tool_error(error.what());
  }

  grpc::ClientContext context;
  if (_options.rpc_timeout > std::chrono::milliseconds::zero()) {
    context.set_deadline(
        std::chrono::system_clock::now() + _options.rpc_timeout);
  }

  SimulateResponse response;
  const grpc::Status rpc_status = _stub.Simulate(&context, request, &response);
  if (!rpc_status.ok()) {
    return mcp::tool_result::error(
        std::format(
            "SimulationService.Simulate failed ({}): {}",
            status_code_name(rpc_status.error_code()),
            rpc_status.error_message()));
  }

  try {
    return mcp::tool_result::ok(to_json_string(response));
  } catch (const std::runtime_error& error) {
    return mcp::tool_result::error(error.what());
  }
}

} // namespace howling::simulation_mcp
