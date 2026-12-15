#pragma once

#include <chrono>
#include <functional>
#include <string_view>

#include "services/authenticate.h"
#include "services/database.h"
#include "services/oauth/notification.h"

namespace howling::oauth {

/**
 * @brief Configuration for proactive Schwab refresh token validation.
 */
struct auth_check_options {
  bool urgent = false;
  std::chrono::system_clock::duration expiry_warning_window =
      std::chrono::hours(24);
  std::function<std::chrono::system_clock::time_point()> now =
      std::chrono::system_clock::now;
  std::function<void(std::string_view)> notify = send_notification;
};

/**
 * @brief Outcome of checking the stored Schwab refresh token.
 */
enum class auth_check_result { VALID, REAUTH_REMINDER_SENT };

/**
 * @brief Checks the stored Schwab refresh token, verifies and rotates it with
 * Schwab, and sends a Telegram reminder if re-authentication is needed or the
 * token is approaching expiration.
 *
 * @param db        Database storing the Schwab refresh token and expiry.
 * @param refresher Token refresher used to validate/rotate the refresh token.
 * @param options   Urgency, warning window, clock, and notifier configuration.
 *
 * @throws std::invalid_argument If `options.now` or `options.notify` is empty.
 * @throws std::exception        On database, notification, or non-auth Schwab
 *                               API failures.
 *
 * @return `VALID` when the token is valid outside the warning window, or
 *         `REAUTH_REMINDER_SENT` when a reminder notification was sent.
 */
auth_check_result check_and_notify_refresh_token(
    database& db,
    token_refresher& refresher,
    const auth_check_options& options = {});

} // namespace howling::oauth
