#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <stdexcept>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "environment/init.h"
#include "services/database.h"
#include "services/db/environment.h"
#include "services/db/register.h"
#include "services/registry/registry.h"
#include "services/security.h"
#include "services/security/register.h"
#include "services/simulation/simulation_server.h"
#include "signaling/cancellation.h"

ABSL_FLAG(
    std::string,
    grpc_address,
    "0.0.0.0:50051",
    "Address and port for the gRPC server.");
ABSL_FLAG(
    std::string,
    mcp_bind_address,
    "127.0.0.1",
    "IP address to bind the simulation MCP HTTP server to.");
ABSL_FLAG(
    int,
    mcp_port,
    8080,
    "TCP port on which the simulation MCP HTTP server listens.");

namespace howling {
namespace {

void run_server() {
  const int mcp_port = absl::GetFlag(FLAGS_mcp_port);
  if (mcp_port < 0 || mcp_port > 65535) {
    throw std::invalid_argument(
        std::format(
            "Flag --mcp_port must be between 0 and 65535, got {}.", mcp_port));
  }

  const cancellation cancel;
  LOG(INFO) << "Simulation server starting...";
  if (cancel.is_cancelled()) return;

  security::register_security_client();
  register_database_client();
  if (cancel.is_cancelled()) return;

  run_simulation_server(
      registry::get_service<database_pool>(),
      registry::get_service<security_client>(),
      cancel,
      {.grpc_address = absl::GetFlag(FLAGS_grpc_address),
       .mcp_bind_address = absl::GetFlag(FLAGS_mcp_bind_address),
       .mcp_port = static_cast<std::uint16_t>(mcp_port),
       .mcp_worker_threads =
           std::max<std::size_t>(1, absl::GetFlag(FLAGS_db_pool_max_size))});
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  try {
    howling::init(argc, argv);
    howling::run_server();
  } catch (const std::exception& e) {
    LOG(FATAL) << "Unhandled exception: " << e.what();
  } catch (...) { LOG(FATAL) << "Unhandled exception of unknown type"; }
  return 0;
}
