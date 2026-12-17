#include <chrono>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/time/time.h"
#include "api/schwab/configuration.h"
#include "api/schwab/connect.h"
#include "api/schwab/oauth.h"
#include "environment/init.h"
#include "net/connect.h"
#include "services/authenticate.h"
#include "services/database.h"
#include "services/db/register.h"
#include "services/oauth/auth_checker.h"
#include "services/oauth/notification.h"
#include "services/registry/registry.h"
#include "services/security.h"
#include "services/security/register.h"
#include "time/conversion.h"
#include "json/value.h"

ABSL_FLAG(
    bool,
    urgent,
    false,
    "Send an urgent pre-market refresh reminder if re-authentication is "
    "needed.");
ABSL_FLAG(
    absl::Duration,
    refresh_expiry_warning_window,
    absl::Hours(24),
    "Send a re-authentication reminder when the refresh token expires within "
    "this window.");

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling {
namespace {

class schwab_token_refresher final : public token_refresher {
public:
  schwab::oauth_tokens refresh_tokens(std::string_view refresh_token) override {
    std::unique_ptr<net::connection> conn =
        net::make_connection(schwab::make_net_url("/"));
    return schwab::refresh_tokens(*conn, refresh_token);
  }
};

std::chrono::system_clock::duration get_expiry_warning_window() {
  const absl::Duration window =
      absl::GetFlag(FLAGS_refresh_expiry_warning_window);
  if (window < absl::ZeroDuration() || window == absl::InfiniteDuration()) {
    throw std::invalid_argument(
        "refresh_expiry_warning_window must be a finite non-negative "
        "duration.");
  }
  return std::chrono::duration_cast<std::chrono::system_clock::duration>(
      to_std_chrono(window));
}

void run() {
  const std::chrono::system_clock::duration warning_window =
      get_expiry_warning_window();

  security::register_security_client();
  register_database_client();
  schwab::fetch_schwab_secrets();

  security_client& security = registry::get_service<security_client>();
  Json::Value telegram_secret = security.get_secret("howling/prod/telegram");
  absl::SetFlag(&FLAGS_telegram_bot_token, telegram_secret["token"].asString());
  absl::SetFlag(&FLAGS_telegram_chat_id, telegram_secret["chat_id"].asString());
  oauth::check_telegram_flags();

  schwab_token_refresher refresher;
  oauth::check_and_notify_refresh_token(
      registry::get_service<database>(),
      refresher,
      {
          .urgent = absl::GetFlag(FLAGS_urgent),
          .expiry_warning_window = warning_window,
      });
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  howling::init(argc, argv);

  try {
    howling::run();
    return 0;
  } catch (const std::exception& e) {
    LOG(ERROR) << "Auth refresh failed: " << e.what();
    std::cerr << "Auth refresh failed: " << e.what() << std::endl;
  } catch (...) {
    LOG(ERROR) << "Auth refresh failed with unknown error.";
    std::cerr << "Auth refresh failed with unknown error." << std::endl;
  }
  return 1;
}
