#include "services/oauth/auth_checker.h"

#include <chrono>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "api/schwab/oauth.h"
#include "services/db/schema/auth_token.h"
#include "services/mock_database.h"
#include "services/mock_token_refresher.h"
#include "services/oauth/errors.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling::oauth {
namespace {

using ::std::chrono::hours;
using ::std::chrono::system_clock;
using ::testing::_;
using ::testing::HasSubstr;
using ::testing::Return;
using ::testing::StrictMock;
using ::testing::Throw;

std::future<std::optional<storage::auth_token>>
make_token_future(std::optional<storage::auth_token> token) {
  std::promise<std::optional<storage::auth_token>> promise;
  promise.set_value(std::move(token));
  return promise.get_future();
}

std::future<void> make_void_future() {
  std::promise<void> promise;
  promise.set_value();
  return promise.get_future();
}

class AuthCheckerTest : public ::testing::Test {
protected:
  system_clock::time_point _fixed_now =
      system_clock::time_point{hours(24 * 100)};
  StrictMock<mock_database> _db;
  StrictMock<mock_token_refresher> _refresher;
  std::vector<std::string> _notifications;

  auth_check_options make_options(bool urgent = false) {
    return auth_check_options{
        .urgent = urgent,
        .expiry_warning_window = hours(24),
        .now = [this]() { return _fixed_now; },
        .notify =
            [this](std::string_view message) {
              _notifications.emplace_back(message);
            },
    };
  }
};

TEST_F(AuthCheckerTest, MissingTokenRecordSendsNormalReminder) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(std::nullopt)));

  EXPECT_EQ(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      auth_check_result::REAUTH_REMINDER_SENT);

  ASSERT_EQ(_notifications.size(), 1);
  EXPECT_THAT(
      _notifications[0],
      HasSubstr(
          "Schwab auth refresh needed (missing refresh token): "
          "time to refresh — send /refresh when ready."));
}

TEST_F(AuthCheckerTest, EmptyRefreshTokenSendsUrgentReminder) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{.service_name = "schwab", .refresh_token = ""})));

  EXPECT_EQ(
      check_and_notify_refresh_token(
          _db, _refresher, make_options(/*urgent=*/true)),
      auth_check_result::REAUTH_REMINDER_SENT);

  ASSERT_EQ(_notifications.size(), 1);
  EXPECT_THAT(
      _notifications[0],
      HasSubstr(
          "URGENT: Schwab auth refresh needed before market open "
          "(missing refresh token): time to refresh — send /refresh when "
          "ready!"));
}

TEST_F(AuthCheckerTest, AuthRejectedSendsReminder) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "stale_refresh",
              .expires_at = _fixed_now + hours(72)})));
  EXPECT_CALL(_refresher, refresh_tokens("stale_refresh"))
      .WillOnce(Throw(auth_rejected_error("400 Bad Request")));

  EXPECT_EQ(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      auth_check_result::REAUTH_REMINDER_SENT);

  ASSERT_EQ(_notifications.size(), 1);
  EXPECT_THAT(_notifications[0], HasSubstr("refresh token rejected"));
  EXPECT_THAT(_notifications[0], HasSubstr("send /refresh when ready."));
}

TEST_F(AuthCheckerTest, TransientRefresherFailurePropagatesWithoutNotifying) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "valid_refresh",
              .expires_at = _fixed_now + hours(72)})));
  EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
      .WillOnce(Throw(std::runtime_error("503 Service Unavailable")));

  EXPECT_THROW(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      std::runtime_error);
  EXPECT_TRUE(_notifications.empty());
}

TEST_F(AuthCheckerTest, MissingExpiresAtSendsReminderAfterRefresh) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "valid_refresh",
              .expires_at = std::nullopt})));
  EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "valid_refresh",
              .expires_in = 1800}));

  EXPECT_EQ(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      auth_check_result::REAUTH_REMINDER_SENT);

  ASSERT_EQ(_notifications.size(), 1);
  EXPECT_THAT(_notifications[0], HasSubstr("expiration unknown"));
}

TEST_F(AuthCheckerTest, ExpiringWithinWarningWindowSendsReminder) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "valid_refresh",
              .expires_at = _fixed_now + hours(12)})));
  EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "valid_refresh",
              .expires_in = 1800}));

  EXPECT_EQ(
      check_and_notify_refresh_token(
          _db, _refresher, make_options(/*urgent=*/true)),
      auth_check_result::REAUTH_REMINDER_SENT);

  ASSERT_EQ(_notifications.size(), 1);
  EXPECT_THAT(_notifications[0], HasSubstr("URGENT:"));
  EXPECT_THAT(_notifications[0], HasSubstr("expires in 12h"));
}

TEST_F(AuthCheckerTest, ValidTokenOutsideWarningWindowDoesNotNotify) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "valid_refresh",
              .expires_at = _fixed_now + hours(48)})));
  EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "valid_refresh",
              .expires_in = 1800}));

  EXPECT_EQ(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      auth_check_result::VALID);
  EXPECT_TRUE(_notifications.empty());
}

TEST_F(AuthCheckerTest, PersistsRotatedRefreshTokenViaTwoArgOverload) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(
          storage::auth_token{
              .service_name = "schwab",
              .refresh_token = "old_refresh",
              .expires_at = _fixed_now + hours(48)})));
  EXPECT_CALL(_refresher, refresh_tokens("old_refresh"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "new_refresh",
              .expires_in = 1800}));
  EXPECT_CALL(_db, save_refresh_token("schwab", "new_refresh"))
      .WillOnce(Return(make_void_future()));

  EXPECT_EQ(
      check_and_notify_refresh_token(_db, _refresher, make_options()),
      auth_check_result::VALID);
  EXPECT_TRUE(_notifications.empty());
}

TEST_F(AuthCheckerTest, PropagatesNotificationFailure) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce(Return(make_token_future(std::nullopt)));

  auth_check_options options = make_options();
  options.notify = [](std::string_view) {
    throw std::runtime_error("Telegram unavailable");
  };

  EXPECT_THROW(
      check_and_notify_refresh_token(_db, _refresher, options),
      std::runtime_error);
}

TEST_F(AuthCheckerTest, RejectsEmptyCallbacks) {
  auth_check_options no_clock = make_options();
  no_clock.now = {};
  EXPECT_THROW(
      check_and_notify_refresh_token(_db, _refresher, no_clock),
      std::invalid_argument);

  auth_check_options no_notify = make_options();
  no_notify.notify = {};
  EXPECT_THROW(
      check_and_notify_refresh_token(_db, _refresher, no_notify),
      std::invalid_argument);
}

TEST_F(AuthCheckerTest, WarningWindowExactBoundaryAndSubMinuteAndExpired) {
  {
    EXPECT_CALL(_db, get_auth_token("schwab"))
        .WillOnce(Return(make_token_future(
            storage::auth_token{
                .service_name = "schwab",
                .refresh_token = "valid_refresh",
                .expires_at = _fixed_now + hours(24)})));
    EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
        .WillOnce(Return(
            schwab::oauth_tokens{
                .access_token = "access",
                .refresh_token = "valid_refresh",
                .expires_in = 1800}));

    EXPECT_EQ(
        check_and_notify_refresh_token(_db, _refresher, make_options()),
        auth_check_result::VALID);
    EXPECT_TRUE(_notifications.empty());
  }

  {
    EXPECT_CALL(_db, get_auth_token("schwab"))
        .WillOnce(Return(make_token_future(
            storage::auth_token{
                .service_name = "schwab",
                .refresh_token = "valid_refresh",
                .expires_at =
                    _fixed_now + hours(24) - std::chrono::seconds(1)})));
    EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
        .WillOnce(Return(
            schwab::oauth_tokens{
                .access_token = "access",
                .refresh_token = "valid_refresh",
                .expires_in = 1800}));

    EXPECT_EQ(
        check_and_notify_refresh_token(_db, _refresher, make_options()),
        auth_check_result::REAUTH_REMINDER_SENT);
    ASSERT_EQ(_notifications.size(), 1);
    EXPECT_THAT(_notifications.back(), HasSubstr("expires in 23h"));
  }

  {
    EXPECT_CALL(_db, get_auth_token("schwab"))
        .WillOnce(Return(make_token_future(
            storage::auth_token{
                .service_name = "schwab",
                .refresh_token = "valid_refresh",
                .expires_at = _fixed_now + std::chrono::seconds(30)})));
    EXPECT_CALL(_refresher, refresh_tokens("valid_refresh"))
        .WillOnce(Return(
            schwab::oauth_tokens{
                .access_token = "access",
                .refresh_token = "valid_refresh",
                .expires_in = 1800}));

    EXPECT_EQ(
        check_and_notify_refresh_token(_db, _refresher, make_options()),
        auth_check_result::REAUTH_REMINDER_SENT);
    ASSERT_EQ(_notifications.size(), 2);
    EXPECT_THAT(_notifications.back(), HasSubstr("expires in 1m"));
  }

  {
    EXPECT_CALL(_db, get_auth_token("schwab"))
        .WillOnce(Return(make_token_future(
            storage::auth_token{
                .service_name = "schwab",
                .refresh_token = "old_refresh",
                .expires_at = _fixed_now - std::chrono::minutes(5)})));
    EXPECT_CALL(_refresher, refresh_tokens("old_refresh"))
        .WillOnce(Return(
            schwab::oauth_tokens{
                .access_token = "access",
                .refresh_token = "rotated_refresh",
                .expires_in = 1800}));
    EXPECT_CALL(_db, save_refresh_token("schwab", "rotated_refresh"))
        .WillOnce(Return(make_void_future()));

    EXPECT_EQ(
        check_and_notify_refresh_token(_db, _refresher, make_options()),
        auth_check_result::REAUTH_REMINDER_SENT);
    ASSERT_EQ(_notifications.size(), 3);
    EXPECT_THAT(_notifications.back(), HasSubstr("refresh token expired"));
  }
}

} // namespace
} // namespace howling::oauth
