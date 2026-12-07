#include <chrono>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/time/time.h"
#include "api/schwab/configuration.h"
#include "environment/init.h"
#include "services/authenticate.h"
#include "services/database.h"
#include "services/db/register.h"
#include "services/oauth/auth_client.h"
#include "services/registry/registry.h"
#include "services/security/register.h"
#include "time/conversion.h"

ABSL_FLAG(
    absl::Duration,
    auth_refresh_timeout,
    absl::Minutes(30),
    "Maximum time to wait for a valid bearer token during auth refresh.");

namespace howling {
namespace {

std::chrono::milliseconds get_refresh_timeout() {
  const absl::Duration timeout = absl::GetFlag(FLAGS_auth_refresh_timeout);
  if (timeout < absl::Milliseconds(1) || timeout == absl::InfiniteDuration()) {
    throw std::invalid_argument(
        "auth_refresh_timeout must be a finite duration of at least 1ms.");
  }
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      to_std_chrono(timeout));
}

void run() {
  const std::chrono::milliseconds timeout = get_refresh_timeout();

  security::register_security_client();
  register_database_client();
  schwab::fetch_schwab_secrets();

  LOG(INFO) << "Refreshing token (timeout: "
            << absl::GetFlag(FLAGS_auth_refresh_timeout) << ").";
  token_manager token_man{
      make_auth_service_stub(),
      registry::get_service<database>(),
      /*refresher=*/nullptr};
  token_man.get_bearer_token(/*clear_cache=*/false, timeout);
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
