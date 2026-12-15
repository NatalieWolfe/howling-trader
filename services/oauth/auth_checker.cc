#include "services/oauth/auth_checker.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "absl/log/log.h"
#include "api/schwab/oauth.h"
#include "services/authenticate.h"
#include "services/database.h"
#include "services/db/schema/auth_token.h"
#include "services/oauth/errors.h"

namespace howling::oauth {
namespace {

using ::std::chrono::duration_cast;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::system_clock;

constexpr std::string_view SERVICE_NAME = "schwab";

std::string format_remaining(system_clock::duration remaining) {
  if (remaining <= system_clock::duration::zero()) return "expired";
  const hours whole_hours = duration_cast<hours>(remaining);
  if (whole_hours.count() >= 1) {
    return std::format("{}h", whole_hours.count());
  }
  const minutes whole_minutes = duration_cast<minutes>(remaining);
  return std::format("{}m", std::max<minutes::rep>(1, whole_minutes.count()));
}

std::string build_reminder_message(bool urgent, std::string_view reason) {
  if (urgent) {
    return std::format(
        "URGENT: Schwab auth refresh needed before market open ({}): "
        "time to refresh — send /refresh when ready!",
        reason);
  }
  return std::format(
      "Schwab auth refresh needed ({}): "
      "time to refresh — send /refresh when ready.",
      reason);
}

} // namespace

auth_check_result check_and_notify_refresh_token(
    database& db,
    token_refresher& refresher,
    const auth_check_options& options) {
  if (!options.now) {
    throw std::invalid_argument("auth_check_options::now must not be empty.");
  }
  if (!options.notify) {
    throw std::invalid_argument(
        "auth_check_options::notify must not be empty.");
  }

  const std::optional<storage::auth_token> token =
      db.get_auth_token(SERVICE_NAME).get();
  if (!token || token->refresh_token.empty()) {
    LOG(INFO) << "Schwab refresh token missing; sending re-auth reminder.";
    options.notify(
        build_reminder_message(options.urgent, "missing refresh token"));
    return auth_check_result::REAUTH_REMINDER_SENT;
  }

  try {
    const schwab::oauth_tokens refreshed =
        refresher.refresh_tokens(token->refresh_token);
    if (!refreshed.refresh_token.empty() &&
        refreshed.refresh_token != token->refresh_token) {
      LOG(INFO) << "Persisting rotated Schwab refresh token.";
      db.save_refresh_token(SERVICE_NAME, refreshed.refresh_token).get();
    }
  } catch (const auth_rejected_error& e) {
    LOG(WARNING) << "Schwab refresh token rejected: " << e.what();
    options.notify(
        build_reminder_message(options.urgent, "refresh token rejected"));
    return auth_check_result::REAUTH_REMINDER_SENT;
  }

  if (!token->expires_at.has_value()) {
    LOG(INFO) << "Schwab refresh token has no recorded expires_at; sending "
                 "re-auth reminder.";
    options.notify(
        build_reminder_message(options.urgent, "expiration unknown"));
    return auth_check_result::REAUTH_REMINDER_SENT;
  }

  const system_clock::duration remaining = *token->expires_at - options.now();
  if (remaining < options.expiry_warning_window) {
    const std::string reason = remaining <= system_clock::duration::zero()
        ? "refresh token expired"
        : std::format("expires in {}", format_remaining(remaining));
    LOG(INFO) << "Schwab refresh token within warning window (" << reason
              << "); sending re-auth reminder.";
    options.notify(build_reminder_message(options.urgent, reason));
    return auth_check_result::REAUTH_REMINDER_SENT;
  }

  LOG(INFO) << "Schwab refresh token is valid (" << format_remaining(remaining)
            << " remaining).";
  return auth_check_result::VALID;
}

} // namespace howling::oauth
