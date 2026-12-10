#pragma once

#include <chrono>
#include <functional>

#include "grpcpp/grpcpp.h"
#include "signaling/cancellation.h"

namespace howling {

/**
 * @brief Configuration for cooperative signal-driven gRPC server shutdown.
 *
 * Thread-compatible: configure before passing to wait_for_grpc_shutdown().
 */
struct grpc_shutdown_options {
  // Polling interval for observing process-wide shutdown signals on the
  // cancellation handle. Must be strictly positive.
  std::chrono::milliseconds poll_interval = std::chrono::milliseconds(50);

  // Grace period passed to grpc::Server::Shutdown(deadline) so active RPCs
  // drain before forcing termination. Must be non-negative.
  std::chrono::milliseconds grace_period = std::chrono::seconds(5);

  // Optional hook invoked on the shutdown watcher thread immediately before
  // grpc::Server::Shutdown(), e.g. to stop an accompanying io_context.
  std::function<void()> on_shutdown = {};
};

/**
 * @brief Blocks in `server.Wait()` until `cancel` is triggered (via SIGINT,
 * SIGTERM, or `cancel.cancel()`) or `server` shuts down externally.
 *
 * Thread safety: Spawns an internal watcher thread observing `cancel`. Any
 * exception thrown by `options.on_shutdown` is caught and logged. On normal
 * return or exception unwind, cancels the internal child cancellation,
 * joins the watcher thread, and ensures `on_shutdown` and `server.Shutdown()`
 * have run before returning.
 *
 * @param server
 *  Started gRPC server whose `Wait()` loop is managed.
 * @param cancel
 *  Cooperative cancellation handle observing shutdown signals.
 * @param options
 *  Polling interval, shutdown grace period, and optional pre-shutdown hook.
 *
 * @throws std::invalid_argument
 *  If `options.poll_interval <= 0` or `options.grace_period < 0`.
 */
void wait_for_grpc_shutdown(
    grpc::Server& server,
    const cancellation& cancel,
    const grpc_shutdown_options& options = {});

} // namespace howling
