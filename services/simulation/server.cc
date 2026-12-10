#include <exception>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "environment/init.h"
#include "services/database.h"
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

namespace howling {
namespace {

void run_server() {
  const cancellation cancel;
  LOG(INFO) << "Simulation server starting...";
  if (cancel.is_cancelled()) return;

  security::register_security_client();
  register_database_client();
  if (cancel.is_cancelled()) return;

  security_client& security = registry::get_service<security_client>();
  database_pool& db_pool = registry::get_service<database_pool>();
  run_simulation_server(
      db_pool,
      security,
      cancel,
      {.grpc_address = absl::GetFlag(FLAGS_grpc_address)});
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
