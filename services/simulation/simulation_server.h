#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/mcp/http_server.h"
#include "services/security.h"
#include "signaling/cancellation.h"

namespace howling {

/**
 * @brief Configuration for running the simulation gRPC and MCP HTTP servers.
 */
struct simulation_server_options {
  // Listening address and port for the gRPC server. Must not be empty.
  std::string grpc_address = "0.0.0.0:50051";

  // Numeric IP address literal to bind the unauthenticated MCP HTTP server.
  // Must not be empty.
  std::string mcp_bind_address = "127.0.0.1";

  // TCP port for the MCP HTTP server (0 selects an ephemeral port).
  std::uint16_t mcp_port = 0;

  // Worker threads for MCP JSON-RPC request dispatch. Must be positive.
  std::size_t mcp_worker_threads = mcp::DEFAULT_WORKER_THREADS;

  // Options forwarded to wait_for_grpc_shutdown().
  grpc_shutdown_options shutdown_options = {};

  // Optional callback invoked once the gRPC server is listening.
  std::function<void(int grpc_port)> on_ready = {};

  // Optional callback invoked once the MCP HTTP server is listening.
  std::function<void(std::uint16_t mcp_port)> on_mcp_ready = {};
};

/**
 * @brief Runs the simulation gRPC server and accompanying unauthenticated MCP
 * HTTP server until `cancel` is triggered (via SIGTERM, SIGINT, or
 * `cancel.cancel()`).
 *
 * @param db_pool  Database pool used by the simulation service.
 * @param security Security client used to mint the gRPC TLS certificate.
 * @param cancel   Cooperative cancellation handle observing shutdown signals.
 * @param options  Listening endpoints, shutdown options, and readiness hooks.
 *
 * @throws std::invalid_argument
 *  If `options.grpc_address` is empty, `options.mcp_bind_address` is empty, or
 *  `options.mcp_worker_threads` is zero.
 * @throws std::runtime_error
 *  If the gRPC or MCP HTTP server fails to bind or start.
 */
void run_simulation_server(
    database_pool& db_pool,
    security_client& security,
    const cancellation& cancel,
    const simulation_server_options& options = {});

} // namespace howling
