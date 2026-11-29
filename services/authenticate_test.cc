#include "services/authenticate.h"

#include <chrono>
#include <csignal>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/time/time.h"
#include "google/protobuf/empty.pb.h"
#include "grpcpp/grpcpp.h"
#include "services/db/schema/auth_token.h"
#include "services/mock_database.h"
#include "services/mock_token_refresher.h"
#include "services/oauth/errors.h"
#include "services/oauth/mock_auth_service.h"
#include "services/oauth/proto/auth_service.grpc.pb.h"
#include "services/oauth/proto/auth_service.pb.h"
#include "signaling/cancellation.h"
#include "signaling/signal_handler.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(absl::Duration, auth_token_cache_ttl);
ABSL_DECLARE_FLAG(absl::Duration, auth_token_pump_period);

namespace howling {
namespace {

using ::testing::_;
using ::testing::InvokeWithoutArgs;
using ::testing::Return;
using ::testing::Throw;

class AuthenticateTest : public ::testing::Test {
protected:
  void SetUp() override {
    absl::SetFlag(&FLAGS_auth_token_cache_ttl, absl::Seconds(1));
    absl::SetFlag(&FLAGS_auth_token_pump_period, absl::Milliseconds(100));

    auto stub = std::make_unique<mock_auth_service_stub>();
    auto refresher = std::make_unique<mock_token_refresher>();
    _stub = stub.get();
    _refresher = refresher.get();

    ON_CALL(_db, get_auth_token("schwab"))
        .WillByDefault(InvokeWithoutArgs([]() {
          std::promise<std::optional<storage::auth_token>> p;
          p.set_value(std::nullopt);
          return p.get_future();
        }));

    ON_CALL(*_stub, RequestLogin(_, _, _))
        .WillByDefault(Return(grpc::Status::OK));

    _manager = std::make_unique<token_manager>(
        defer_pump_start, std::move(stub), _db, std::move(refresher));
  }

  mock_auth_service_stub* _stub;
  mock_database _db;
  mock_token_refresher* _refresher;
  std::unique_ptr<token_manager> _manager;
};

TEST_F(AuthenticateTest, GetBearerTokenFromCache) {
  // First call to populate cache.
  std::promise<std::optional<storage::auth_token>> p;
  p.set_value(storage::auth_token{.refresh_token = "refresh_token_1"});
  EXPECT_CALL(_db, get_auth_token("schwab")).WillOnce(Return(p.get_future()));

  EXPECT_CALL(*_refresher, refresh_tokens("refresh_token_1"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access_token_1",
              .refresh_token = "refresh_token_1",
              .expires_in = 3600}));

  _manager->start_pump(); // Only necessary when pump start is deferred.
  EXPECT_EQ(_manager->get_bearer_token(), "access_token_1");

  // Second call should return from cache without DB or refresher calls.
  EXPECT_EQ(_manager->get_bearer_token(), "access_token_1");
}

TEST_F(AuthenticateTest, GetBearerTokenRefreshesWhenExpired) {
  std::promise<std::optional<storage::auth_token>> p1;
  p1.set_value(storage::auth_token{.refresh_token = "refresh_token_1"});
  EXPECT_CALL(_db, get_auth_token("schwab")).WillOnce(Return(p1.get_future()));

  EXPECT_CALL(*_refresher, refresh_tokens("refresh_token_1"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access_token_1",
              .refresh_token = "refresh_token_1",
              .expires_in = 3600}));

  _manager->start_pump(); // Only necessary when pump start is deferred.
  EXPECT_EQ(_manager->get_bearer_token(), "access_token_1");

  // Force clear cache
  EXPECT_CALL(_db, get_auth_token("schwab")).WillOnce([&](std::string_view) {
    std::promise<std::optional<storage::auth_token>> p;
    p.set_value(storage::auth_token{.refresh_token = "refresh_token_2"});
    return p.get_future();
  });

  EXPECT_CALL(*_refresher, refresh_tokens("refresh_token_2"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access_token_2",
              .refresh_token = "refresh_token_2",
              .expires_in = 3600}));

  EXPECT_EQ(_manager->get_bearer_token(true), "access_token_2");
}

TEST_F(AuthenticateTest, RequestLoginWhenNoRefreshToken) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce([](std::string_view) {
        std::promise<std::optional<storage::auth_token>> p;
        p.set_value(std::nullopt);
        return p.get_future();
      })
      .WillOnce([](std::string_view) {
        std::promise<std::optional<storage::auth_token>> p;
        p.set_value(storage::auth_token{.refresh_token = "new_refresh_token"});
        return p.get_future();
      });

  EXPECT_CALL(*_stub, RequestLogin(_, _, _)).WillOnce(Return(grpc::Status::OK));

  EXPECT_CALL(*_refresher, refresh_tokens("new_refresh_token"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "new_access_token",
              .refresh_token = "new_refresh_token",
              .expires_in = 3600}));

  _manager->start_pump(); // Only necessary when pump start is deferred.
  EXPECT_EQ(_manager->get_bearer_token(), "new_access_token");
}

TEST_F(AuthenticateTest, UpdatesRefreshTokenIfChanged) {
  std::promise<std::optional<storage::auth_token>> p;
  p.set_value(storage::auth_token{.refresh_token = "old_refresh_token"});
  EXPECT_CALL(_db, get_auth_token("schwab")).WillOnce(Return(p.get_future()));

  EXPECT_CALL(*_refresher, refresh_tokens("old_refresh_token"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access_token",
              .refresh_token = "new_refresh_token",
              .expires_in = 3600}));

  std::promise<void> save_p;
  save_p.set_value();
  EXPECT_CALL(_db, save_refresh_token("schwab", "new_refresh_token"))
      .WillOnce(Return(save_p.get_future()));

  _manager->start_pump(); // Only necessary when pump start is deferred.
  EXPECT_EQ(_manager->get_bearer_token(), "access_token");
}

TEST_F(AuthenticateTest, TimeoutsWhenNoTokenAvailable) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillRepeatedly([](std::string_view) {
        std::promise<std::optional<storage::auth_token>> p;
        p.set_value(std::nullopt);
        return p.get_future();
      });

  EXPECT_CALL(*_stub, RequestLogin(_, _, _))
      .WillRepeatedly(Return(grpc::Status::OK));

  _manager->start_pump(); // Only necessary when pump start is deferred.
  EXPECT_THROW(
      _manager->get_bearer_token(false, std::chrono::milliseconds(500)),
      std::runtime_error);
}

TEST_F(AuthenticateTest, ImmediateReauthOnAuthRejection) {
  EXPECT_CALL(_db, get_auth_token("schwab"))
      .WillOnce([](std::string_view) {
        std::promise<std::optional<storage::auth_token>> p;
        p.set_value(storage::auth_token{.refresh_token = "rejected_token"});
        return p.get_future();
      })
      .WillOnce([](std::string_view) {
        std::promise<std::optional<storage::auth_token>> p;
        p.set_value(storage::auth_token{.refresh_token = "new_refresh_token"});
        return p.get_future();
      });

  EXPECT_CALL(*_refresher, refresh_tokens("rejected_token"))
      .WillOnce(
          Throw(auth_rejected_error("Schwab auth rejected: 400 Bad Request")));

  // RequestLogin should be called immediately on attempt #1.
  EXPECT_CALL(*_stub, RequestLogin(_, _, _)).WillOnce(Return(grpc::Status::OK));

  EXPECT_CALL(*_refresher, refresh_tokens("new_refresh_token"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "new_access_token",
              .refresh_token = "new_refresh_token",
              .expires_in = 3600}));

  _manager->start_pump();
  EXPECT_EQ(_manager->get_bearer_token(), "new_access_token");
}

TEST_F(AuthenticateTest, TransientErrorDoesNotTriggerImmediateRequestLogin) {
  std::promise<std::optional<storage::auth_token>> p;
  p.set_value(storage::auth_token{.refresh_token = "token_1"});
  EXPECT_CALL(_db, get_auth_token("schwab")).WillOnce(Return(p.get_future()));

  // Refresher throws a transient runtime_error on the first attempt.
  EXPECT_CALL(*_refresher, refresh_tokens("token_1"))
      .WillOnce(Throw(std::runtime_error("temporary network error")))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access_token_1",
              .refresh_token = "token_1",
              .expires_in = 3600}));

  // RequestLogin should NOT be called on a transient failure.
  EXPECT_CALL(*_stub, RequestLogin(_, _, _)).Times(0);

  _manager->start_pump();
  EXPECT_EQ(_manager->get_bearer_token(), "access_token_1");
}

TEST_F(AuthenticateTest, AbortsImmediatelyWhenAlreadyCancelled) {
  cancellation cancel;
  cancel.cancel();

  const auto start = std::chrono::steady_clock::now();
  EXPECT_THROW(
      _manager->get_bearer_token(
          /*clear_cache=*/false, /*timeout=*/std::chrono::seconds(10), cancel),
      std::runtime_error);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(elapsed, std::chrono::seconds(1));
}

TEST_F(AuthenticateTest, AbortsPromptlyWhenCancelledWhileWaiting) {
  cancellation cancel;

  std::jthread canceller([&cancel]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cancel.cancel();
  });

  const auto start = std::chrono::steady_clock::now();
  EXPECT_THROW(
      _manager->get_bearer_token(
          /*clear_cache=*/false, /*timeout=*/std::chrono::seconds(10), cancel),
      std::runtime_error);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(elapsed, std::chrono::seconds(1));
}

TEST_F(AuthenticateTest, AbortsPromptlyOnShutdownSignal) {
  if (!signal_handler::is_initialized()) { signal_handler::initialize(); }
  signal_handler::instance().reset_signal();

  struct signal_reset_guard {
    ~signal_reset_guard() { signal_handler::instance().reset_signal(); }
  } guard;

  std::jthread signaller([]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::raise(SIGINT);
  });

  const auto start = std::chrono::steady_clock::now();
  EXPECT_THROW(
      _manager->get_bearer_token(
          /*clear_cache=*/false, /*timeout=*/std::chrono::seconds(10)),
      std::runtime_error);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(elapsed, std::chrono::seconds(1));
}

} // namespace
} // namespace howling
