#include "services/oauth/oauth_server.h"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "boost/asio/io_context.hpp"
#include "grpcpp/grpcpp.h"
#include "grpcpp/security/server_credentials.h"
#include "services/database.h"
#include "services/grpc_shutdown.h"
#include "services/oauth/auth_service.h"
#include "services/oauth/oauth_exchanger_impl.h"
#include "services/oauth/oauth_http_service.h"
#include "services/oauth/telegram_poller.h"
#include "services/security.h"
#include "services/security/certificate_bundle.h"
#include "signaling/cancellation.h"

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling {
namespace {

struct grpc_server_guard {
  grpc::Server& server;
  bool shutdown_handled = false;

  ~grpc_server_guard() {
    if (!shutdown_handled) server.Shutdown();
  }
};

struct http_thread_guard {
  boost::asio::io_context& ioc;
  std::jthread thread;

  ~http_thread_guard() {
    ioc.stop();
    if (thread.joinable()) thread.join();
  }
};

struct poller_thread_guard {
  cancellation& cancel;
  std::jthread thread;

  ~poller_thread_guard() {
    cancel.cancel();
    if (thread.joinable()) thread.join();
  }
};

std::shared_ptr<grpc::ServerCredentials>
make_server_credentials(security_client& security) {
  // TODO: Manage the certificate role and common name more flexibly using flags
  // or other configuration values.
  certificate_bundle grpc_cert = security.create_certificate(
      "howling-node-role", "howling-oauth.howling-app.svc.cluster.local");
  grpc::SslServerCredentialsOptions ssl_options;
  ssl_options.pem_root_certs = grpc_cert.ca_chain;
  ssl_options.pem_key_cert_pairs.push_back(
      {.private_key = grpc_cert.private_key,
       .cert_chain = grpc_cert.certificate});
  return grpc::SslServerCredentials(ssl_options);
}

} // namespace

void run_oauth_server(
    database& db,
    security_client& security,
    const cancellation& cancel,
    const oauth_server_options& options) {
  if (options.grpc_address.empty()) {
    throw std::invalid_argument("--grpc_address must not be empty.");
  }
  if (cancel.is_cancelled()) return;

  boost::asio::io_context ioc{/*concurrency_hint=*/1};
  oauth_http_service http_service(
      ioc, options.http_port, db, std::make_unique<oauth_exchanger_impl>());

  auth_service service(db);
  grpc::ServerBuilder builder;
  int grpc_port = 0;
  builder.AddListeningPort(
      options.grpc_address, make_server_credentials(security), &grpc_port);
  builder.RegisterService(&service);

  if (cancel.is_cancelled()) return;

  std::unique_ptr<grpc::Server> server(builder.BuildAndStart());
  if (!server || grpc_port == 0) {
    if (server) server->Shutdown();
    throw std::runtime_error("Failed to start gRPC server.");
  }
  grpc_server_guard server_guard{*server};

  http_service.start();
  http_thread_guard http_guard{ioc, std::jthread([&ioc]() {
                                 LOG(INFO) << "HTTP Server starting...";
                                 ioc.run();
                               })};

  const std::uint16_t bound_http_port = http_service.bound_port();
  LOG(INFO) << "HTTP Server listening on port " << bound_http_port;
  LOG(INFO) << "gRPC Server listening on " << options.grpc_address << " (port "
            << grpc_port << ")";

  cancellation poller_cancel = cancellation::with_parent(cancel);
  std::unique_ptr<oauth::telegram_poller> poller;
  std::unique_ptr<poller_thread_guard> poller_guard;
  if (options.enable_telegram_polling &&
      !absl::GetFlag(FLAGS_telegram_bot_token).empty() &&
      !absl::GetFlag(FLAGS_telegram_chat_id).empty()) {
    poller = std::make_unique<oauth::telegram_poller>(db);
    poller_guard = std::make_unique<poller_thread_guard>(
        poller_cancel, std::jthread([&poller, &poller_cancel]() {
          LOG(INFO) << "Telegram poller starting...";
          poller->run(poller_cancel);
        }));
  }

  if (options.on_ready) options.on_ready(grpc_port, bound_http_port);

  grpc_shutdown_options shutdown_options = options.shutdown_options;
  auto user_on_shutdown = std::move(shutdown_options.on_shutdown);
  shutdown_options.on_shutdown =
      [&ioc, user_on_shutdown = std::move(user_on_shutdown)]() {
        ioc.stop();
        if (user_on_shutdown) user_on_shutdown();
      };

  wait_for_grpc_shutdown(*server, cancel, shutdown_options);
  server_guard.shutdown_handled = true;
}

} // namespace howling
