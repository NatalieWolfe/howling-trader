#include "services/simulation/simulation_server.h"

#include <memory>
#include <stdexcept>
#include <string>

#include "absl/log/log.h"
#include "grpcpp/grpcpp.h"
#include "grpcpp/security/server_credentials.h"
#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/security.h"
#include "services/security/certificate_bundle.h"
#include "services/simulation/service.h"
#include "signaling/cancellation.h"

namespace howling {
namespace {

std::shared_ptr<grpc::ServerCredentials>
make_server_credentials(security_client& security) {
  // TODO: Manage the certificate role and common name more flexibly using flags
  // or other configuration values.
  certificate_bundle grpc_cert = security.create_certificate(
      "howling-node-role", "howling-simulation.howling-app.svc.cluster.local");
  grpc::SslServerCredentialsOptions ssl_options;
  ssl_options.pem_root_certs = grpc_cert.ca_chain;
  ssl_options.pem_key_cert_pairs.push_back(
      {.private_key = grpc_cert.private_key,
       .cert_chain = grpc_cert.certificate});
  return grpc::SslServerCredentials(ssl_options);
}

} // namespace

void run_simulation_server(
    database_pool& db_pool,
    security_client& security,
    const cancellation& cancel,
    const simulation_server_options& options) {
  if (options.grpc_address.empty()) {
    throw std::invalid_argument("--grpc_address must not be empty.");
  }
  if (cancel.is_cancelled()) return;

  simulation_service service{db_pool};
  grpc::ServerBuilder builder;
  int grpc_port = 0;
  builder.AddListeningPort(
      options.grpc_address, make_server_credentials(security), &grpc_port);
  builder.RegisterService(&service);

  if (cancel.is_cancelled()) return;

  std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
  if (!server) {
    throw std::runtime_error(
        "Failed to start gRPC server on " + options.grpc_address);
  }
  if (grpc_port == 0) {
    server->Shutdown();
    server->Wait();
    throw std::runtime_error(
        "gRPC server failed to bind listening port on " + options.grpc_address);
  }

  LOG(INFO) << "gRPC Server listening on " << options.grpc_address << " (port "
            << grpc_port << ")";
  if (options.on_ready) options.on_ready(grpc_port);

  wait_for_grpc_shutdown(*server, cancel, options.shutdown_options);
}

} // namespace howling
