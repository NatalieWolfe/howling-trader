#include <cstdint>
#include <exception>
#include <string>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "api/schwab/configuration.h"
#include "environment/init.h"
#include "services/database.h"
#include "services/db/register.h"
#include "services/oauth/notification.h"
#include "services/oauth/oauth_server.h"
#include "services/registry/registry.h"
#include "services/security.h"
#include "services/security/register.h"
#include "signaling/cancellation.h"

ABSL_FLAG(
    std::string,
    grpc_address,
    "0.0.0.0:50051",
    "Address and port for the gRPC server.");
ABSL_FLAG(uint16_t, http_port, 8080, "Port for the HTTP server.");

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling {
namespace {

void run_server() {
  const cancellation cancel;
  LOG(INFO) << "Oauth server starting...";

  security::register_security_client();
  register_database_client();
  schwab::fetch_schwab_secrets();

  security_client& security = registry::get_service<security_client>();
  Json::Value telegram_secret = security.get_secret("howling/prod/telegram");
  absl::SetFlag(&FLAGS_telegram_bot_token, telegram_secret["token"].asString());
  absl::SetFlag(&FLAGS_telegram_chat_id, telegram_secret["chat_id"].asString());
  oauth::check_telegram_flags();

  if (cancel.is_cancelled()) return;

  run_oauth_server(
      registry::get_service<database>(),
      security,
      cancel,
      {.grpc_address = absl::GetFlag(FLAGS_grpc_address),
       .http_port = absl::GetFlag(FLAGS_http_port),
       .enable_telegram_polling = true});
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  try {
    howling::init(argc, argv);
    howling::run_server();
  } catch (const std::exception& e) {
    LOG(FATAL) << "Unhandled exception: " << e.what();
  }
  return 0;
}
