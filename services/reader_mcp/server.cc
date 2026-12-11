#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <format>
#include <stdexcept>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "boost/asio/io_context.hpp"
#include "boost/asio/steady_timer.hpp"
#include "boost/system/error_code.hpp"
#include "environment/init.h"
#include "services/db/environment.h"
#include "services/db/reader/reader_db.h"
#include "services/db/reader/register.h"
#include "services/mcp/http_server.h"
#include "services/reader_mcp/service.h"
#include "services/registry/registry.h"
#include "signaling/cancellation.h"

ABSL_FLAG(
    int, port, 8080, "TCP port on which the reader MCP HTTP server listens.");
ABSL_FLAG(
    std::string,
    bind_address,
    "127.0.0.1",
    "IP address to bind the reader MCP HTTP server to.");

namespace howling::reader_mcp {
namespace {

constexpr std::chrono::milliseconds SHUTDOWN_POLL_INTERVAL{50};

void schedule_shutdown_poll(
    boost::asio::steady_timer& timer,
    boost::asio::io_context& io_context,
    const cancellation& cancel) {
  timer.expires_after(SHUTDOWN_POLL_INTERVAL);
  timer.async_wait(
      [&timer, &io_context, &cancel](const boost::system::error_code& error) {
        if (error) return;
        if (cancel.is_cancelled()) {
          LOG(INFO) << "Received signal " << cancel.received_signal()
                    << ", shutting down reader MCP server.";
          io_context.stop();
          return;
        }
        schedule_shutdown_poll(timer, io_context, cancel);
      });
}

void run_server() {
  const int port = absl::GetFlag(FLAGS_port);
  if (port < 0 || port > 65535) {
    throw std::invalid_argument(
        std::format("Flag --port must be between 0 and 65535, got {}.", port));
  }

  const cancellation cancel;
  LOG(INFO) << "Reader MCP server starting...";
  if (cancel.is_cancelled()) {
    LOG(INFO) << "Received signal " << cancel.received_signal()
              << " during startup, skipping serve loop.";
    return;
  }

  register_reader_db();
  reader_db_pool& db_pool = registry::get_service<reader_db_pool>();
  reader_mcp_service service(db_pool);

  // Size worker threads 1:1 with the maximum database connection pool size so
  // concurrent request handling matches available database connections.
  const std::size_t worker_threads =
      std::max<std::size_t>(1, absl::GetFlag(FLAGS_db_pool_max_size));

  boost::asio::io_context io_context;
  mcp::mcp_http_server server(
      io_context,
      service.dispatcher(),
      mcp::http_server_options{
          .bind_address = absl::GetFlag(FLAGS_bind_address),
          .port = static_cast<unsigned short>(port),
          .worker_threads = worker_threads});

  const cancellation::callback_registration cancel_registration =
      cancel.on_cancel([&io_context]() { io_context.stop(); });
  boost::asio::steady_timer shutdown_poll_timer(io_context);

  if (cancel.is_cancelled()) {
    LOG(INFO) << "Received signal " << cancel.received_signal()
              << " during startup, skipping serve loop.";
  } else {
    server.start();
    schedule_shutdown_poll(shutdown_poll_timer, io_context, cancel);
    LOG(INFO) << "Reader MCP HTTP server listening on "
              << absl::GetFlag(FLAGS_bind_address) << ":" << server.bound_port()
              << " with " << worker_threads << " worker thread(s).";
    io_context.run();
  }
  shutdown_poll_timer.cancel();
  server.stop();
  LOG(INFO) << "Reader MCP server stopped cleanly.";
}

} // namespace
} // namespace howling::reader_mcp

int main(int argc, char** argv) {
  try {
    howling::init(argc, argv);
    howling::reader_mcp::run_server();
  } catch (const std::exception& error) {
    LOG(FATAL) << "Unhandled exception: " << error.what();
  } catch (...) { LOG(FATAL) << "Unhandled exception of unknown type."; }
  return 0;
}
