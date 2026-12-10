#pragma once

#include <functional>
#include <string>

#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/security.h"
#include "signaling/cancellation.h"

namespace howling {

/**
 * @brief Configuration for running the simulation gRPC server.
 */
struct simulation_server_options {
  // Listening address and port for the gRPC server. Must not be empty.
  std::string grpc_address = "0.0.0.0:50051";

  // Options forwarded to wait_for_grpc_shutdown().
  grpc_shutdown_options shutdown_options = {};

  // Optional callback invoked once the gRPC server is listening.
  std::function<void(int grpc_port)> on_ready = {};
};

/**
 * @brief Runs the simulation gRPC server until `cancel` is triggered (via
 * SIGTERM, SIGINT, or `cancel.cancel()`).
 *
 * @param db_pool  Database pool used by the simulation service.
 * @param security Security client used to mint the gRPC TLS certificate.
 * @param cancel   Cooperative cancellation handle observing shutdown signals.
 * @param options  Listening endpoint, shutdown options, and readiness hook.
 *
 * @throws std::invalid_argument If `options.grpc_address` is empty.
 * @throws std::runtime_error    If the gRPC server fails to bind or start.
 */
void run_simulation_server(
    database_pool& db_pool,
    security_client& security,
    const cancellation& cancel,
    const simulation_server_options& options = {});

} // namespace howling
