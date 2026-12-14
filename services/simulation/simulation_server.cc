#include "services/simulation/simulation_server.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "absl/log/log.h"
#include "boost/asio/io_context.hpp"
#include "grpcpp/grpcpp.h"
#include "grpcpp/security/server_credentials.h"
#include "grpcpp/support/channel_arguments.h"
#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/mcp/http_server.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "services/security.h"
#include "services/security/certificate_bundle.h"
#include "services/simulation/mcp/service.h"
#include "services/simulation/service.h"
#include "signaling/cancellation.h"

namespace howling {
namespace {

struct grpc_server_guard {
  grpc::Server& server;
  bool shutdown_handled = false;

  ~grpc_server_guard() {
    if (!shutdown_handled) {
      server.Shutdown();
      server.Wait();
    }
  }
};

struct http_server_guard {
  mcp::mcp_http_server& mcp_server;
  boost::asio::io_context& io_context;
  std::jthread thread;

  ~http_server_guard() {
    mcp_server.stop();
    io_context.stop();
    if (thread.joinable()) thread.join();
  }
};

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
  if (options.mcp_bind_address.empty()) {
    throw std::invalid_argument("--mcp_bind_address must not be empty.");
  }
  if (options.mcp_worker_threads == 0) {
    throw std::invalid_argument("mcp_worker_threads must be positive.");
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
  grpc_server_guard server_guard{*server};

  const std::shared_ptr<grpc::Channel> in_process_channel =
      server->InProcessChannel(grpc::ChannelArguments());
  const std::unique_ptr<SimulationService::Stub> stub =
      SimulationService::NewStub(in_process_channel);
  simulation_mcp::simulation_mcp_service mcp_service(*stub);

  boost::asio::io_context io_context{/*concurrency_hint=*/1};
  mcp::mcp_http_server mcp_server(
      io_context,
      mcp_service.dispatcher(),
      mcp::http_server_options{
          .bind_address = options.mcp_bind_address,
          .port = options.mcp_port,
          .worker_threads = options.mcp_worker_threads});

  mcp_server.start();
  http_server_guard http_guard{
      mcp_server, io_context, std::jthread([&io_context]() {
        LOG(INFO) << "Simulation MCP HTTP Server starting...";
        io_context.run();
      })};

  const std::uint16_t bound_mcp_port = mcp_server.bound_port();
  LOG(INFO) << "gRPC Server listening on " << options.grpc_address << " (port "
            << grpc_port << ")";
  LOG(INFO) << "Simulation MCP HTTP server listening on "
            << options.mcp_bind_address << ":" << bound_mcp_port << " with "
            << options.mcp_worker_threads << " worker thread(s).";

  if (options.on_ready) options.on_ready(grpc_port);
  if (options.on_mcp_ready) options.on_mcp_ready(bound_mcp_port);

  grpc_shutdown_options shutdown_options = options.shutdown_options;
  std::function<void()> user_on_shutdown =
      std::move(shutdown_options.on_shutdown);
  shutdown_options.on_shutdown = [&mcp_server,
                                  &io_context,
                                  user_on_shutdown =
                                      std::move(user_on_shutdown)]() {
    mcp_server.stop();
    io_context.stop();
    if (user_on_shutdown) user_on_shutdown();
  };

  wait_for_grpc_shutdown(*server, cancel, shutdown_options);
  server_guard.shutdown_handled = true;
}

} // namespace howling
