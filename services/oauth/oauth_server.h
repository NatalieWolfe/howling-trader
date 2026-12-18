#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/security.h"
#include "signaling/cancellation.h"

namespace howling {

/**
 * @brief Configuration for running the OAuth HTTP and gRPC server.
 */
struct oauth_server_options {
  // Listening address and port for the gRPC server. Must not be empty.
  std::string grpc_address = "0.0.0.0:50051";

  // Listening port for the HTTP server (0 selects an ephemeral port).
  std::uint16_t http_port = 8080;

  // Options forwarded to wait_for_grpc_shutdown().
  grpc_shutdown_options shutdown_options = {};

  // Optional callback invoked once both HTTP and gRPC servers are listening.
  std::function<void(int grpc_port, std::uint16_t http_port)> on_ready = {};

  // Enables background Telegram getUpdates long polling for /refresh.
  bool enable_telegram_polling = false;
};

/**
 * @brief Runs the OAuth HTTP and gRPC servers until `cancel` is triggered
 * (via SIGTERM, SIGINT, or `cancel.cancel()`).
 *
 * @param db       Database used by the OAuth HTTP and gRPC services.
 * @param security Security client used to mint the gRPC TLS certificate.
 * @param cancel   Cooperative cancellation handle observing shutdown signals.
 * @param options  Listening endpoints, shutdown options, and readiness hook.
 *
 * @throws std::invalid_argument If `options.grpc_address` is empty.
 * @throws std::runtime_error    If the gRPC server fails to bind or start.
 */
void run_oauth_server(
    database& db,
    security_client& security,
    const cancellation& cancel,
    const oauth_server_options& options = {});

} // namespace howling
