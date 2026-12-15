#include "services/oauth/mock_oauth_exchanger.h"
#include "services/oauth/oauth_http_service.h"

#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "absl/time/time.h"
#include "api/schwab/oauth.h"
#include "boost/asio.hpp"
#include "boost/beast.hpp"
#include "net/connect.h"
#include "services/authenticate.h"
#include "services/authenticate_test_utils.h"
#include "services/database.h"
#include "services/db/schema/auth_token.h"
#include "services/mock_database.h"
#include "services/mock_token_refresher.h"
#include "services/oauth/mock_auth_service.h"
#include "services/oauth/telegram_server_fake.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(absl::Duration, schwab_auth_timeout);
ABSL_DECLARE_FLAG(absl::Duration, auth_token_pump_period);
ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;

using ::std::chrono::system_clock;
using ::testing::_;
using ::testing::InvokeWithoutArgs;
using ::testing::Return;

using http_response =
    ::boost::beast::http::response<::boost::beast::http::dynamic_body>;
using http_request =
    ::boost::beast::http::request<::boost::beast::http::dynamic_body>;

unsigned short get_port() {
  static unsigned short available_port = 18080;
  return ++available_port;
}

struct test_server {
  test_server() : port{get_port()}, service{} {
    auto oauth_exchanger = std::make_unique<mock_oauth_exchanger>();

    auto stub = std::make_unique<mock_auth_service_stub>();
    auto refresher = std::make_unique<mock_token_refresher>();

    token_man = std::make_unique<token_manager>(
        defer_pump_start, std::move(stub), db, std::move(refresher));
    set_test_token_manager(*token_man);

    exchanger = oauth_exchanger.get();
    service = std::make_unique<oauth_http_service>(
        ioc, port, db, std::move(oauth_exchanger));
    service->start();
    server_thread = std::jthread([this]() { ioc.run(); });
    // Give the server a moment to start and enter the accept loop.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    ON_CALL(db, get_auth_token(_)).WillByDefault(InvokeWithoutArgs([]() {
      std::promise<std::optional<storage::auth_token>> p;
      p.set_value(
          storage::auth_token{
              .notice_token = "state",
              .last_notified_at = system_clock::now()});
      return p.get_future();
    }));
  }

  ~test_server() {
    clear_test_token_manager();
    ioc.stop();
    if (server_thread.joinable()) server_thread.join();
  }

  asio::io_context ioc;
  unsigned short port;
  mock_database db;
  mock_oauth_exchanger* exchanger;
  std::unique_ptr<token_manager> token_man;
  std::unique_ptr<oauth_http_service> service;
  std::jthread server_thread;
};

struct test_client {
  explicit test_client(unsigned short port) : stream{ioc} {
    asio::ip::tcp::resolver resolver{ioc};
    auto const results = resolver.resolve("127.0.0.1", std::to_string(port));
    stream.connect(results);
  }

  ~test_client() {
    beast::error_code ec;
    stream.socket().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
  }

  asio::io_context ioc;
  beast::tcp_stream stream;
};

class OauthHttpServiceTest : public testing::Test {
protected:
  void SetUp() {
    absl::SetFlag(&FLAGS_auth_token_pump_period, absl::Seconds(1));
  }

  absl::FlagSaver _flag_saver;
};

using SchwabOauthCallbackTest = OauthHttpServiceTest;
using StatusTest = OauthHttpServiceTest;
using SchwabStatusTest = OauthHttpServiceTest;

// MARK: GET /schwab/oauth-callback

TEST_F(SchwabOauthCallbackTest, ReturnsOkAndStoresToken) {
  oauth::telegram_server_fake telegram_server;
  telegram_server.start();
  test_server server;
  test_client client{server.port};

  EXPECT_CALL(*server.exchanger, exchange("test_code"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "refresh",
              .expires_in = 3600}));

  std::promise<system_clock::time_point> save_promise;
  std::future<system_clock::time_point> save_future = save_promise.get_future();
  EXPECT_CALL(server.db, save_refresh_token("schwab", "refresh", _))
      .WillOnce([&](std::string_view,
                    std::string_view,
                    system_clock::time_point expires_at) {
        save_promise.set_value(expires_at);
        std::promise<void> p;
        p.set_value();
        return p.get_future();
      });

  const system_clock::time_point before = system_clock::now();
  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=state", 11};
  req.set(http::field::host, "127.0.0.1");
  req.set(http::field::user_agent, "test-client");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);
  const system_clock::time_point after = system_clock::now();

  EXPECT_EQ(res.result(), http::status::ok);
  EXPECT_TRUE(
      res.body().find("Authentication successful") != std::string::npos);

  ASSERT_EQ(
      save_future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
  const system_clock::time_point saved_expiry = save_future.get();
  EXPECT_GE(
      saved_expiry, before + std::chrono::days(7) - std::chrono::seconds(1));
  EXPECT_LE(
      saved_expiry, after + std::chrono::days(7) + std::chrono::seconds(1));

  ASSERT_TRUE(
      telegram_server.wait_for_request_count(1, std::chrono::seconds(1)));
  EXPECT_EQ(
      telegram_server.last_request_target(),
      "/bot" + std::string{oauth::telegram_server_fake::BOT_TOKEN} +
          "/sendMessage");
  const Json::Value notification_body =
      to_json(telegram_server.last_request_body());
  EXPECT_EQ(
      notification_body["chat_id"].asString(),
      oauth::telegram_server_fake::CHAT_ID);
  EXPECT_NE(
      notification_body["text"].asString().find("Schwab OAuth completed"),
      std::string::npos);
}

TEST_F(SchwabOauthCallbackTest, ReturnsOkWhenTelegramNotificationFails) {
  oauth::telegram_server_fake telegram_server;
  telegram_server.set_send_message_error_count(1, 500, "telegram down");
  telegram_server.start();
  test_server server;
  test_client client{server.port};

  EXPECT_CALL(*server.exchanger, exchange("test_code"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "refresh",
              .expires_in = 3600}));

  std::promise<void> save_promise;
  std::future<void> save_future = save_promise.get_future();
  EXPECT_CALL(server.db, save_refresh_token("schwab", "refresh", _))
      .WillOnce(
          [&](std::string_view, std::string_view, system_clock::time_point) {
            save_promise.set_value();
            std::promise<void> p;
            p.set_value();
            return p.get_future();
          });

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=state", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::ok);
  EXPECT_TRUE(
      res.body().find("Authentication successful") != std::string::npos);
  EXPECT_EQ(
      save_future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
}

TEST_F(SchwabOauthCallbackTest, ReturnsOkWhenTelegramFlagsUnset) {
  absl::SetFlag(&FLAGS_telegram_bot_token, "");
  absl::SetFlag(&FLAGS_telegram_chat_id, "");
  test_server server;
  test_client client{server.port};

  EXPECT_CALL(*server.exchanger, exchange("test_code"))
      .WillOnce(Return(
          schwab::oauth_tokens{
              .access_token = "access",
              .refresh_token = "refresh",
              .expires_in = 3600}));

  EXPECT_CALL(server.db, save_refresh_token("schwab", "refresh", _))
      .WillOnce(
          [](std::string_view, std::string_view, system_clock::time_point) {
            std::promise<void> p;
            p.set_value();
            return p.get_future();
          });

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=state", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::ok);
  EXPECT_TRUE(
      res.body().find("Authentication successful") != std::string::npos);
}

TEST_F(SchwabOauthCallbackTest, MissingStateReturnsBadRequest) {
  test_server server;
  test_client client{server.port};

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::bad_request);
}

TEST_F(SchwabOauthCallbackTest, WrongStateReturnsNotFound) {
  test_server server;
  test_client client{server.port};

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=wrong", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::not_found);
}

TEST_F(SchwabOauthCallbackTest, NoSavedStateReturnsNotFound) {
  test_server server;
  test_client client{server.port};

  EXPECT_CALL(server.db, get_auth_token(_)).WillOnce([](std::string_view) {
    std::promise<std::optional<storage::auth_token>> p;
    p.set_value(std::nullopt);
    return p.get_future();
  });

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=state", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::not_found);
}

TEST_F(SchwabOauthCallbackTest, ExpiredStateReturnsBadRequest) {
  test_server server;
  test_client client{server.port};

  EXPECT_CALL(server.db, get_auth_token(_)).WillOnce([](std::string_view) {
    std::promise<std::optional<storage::auth_token>> p;
    p.set_value(
        storage::auth_token{
            .notice_token = "state",
            .last_notified_at = system_clock::now() - std::chrono::hours(48)});
    return p.get_future();
  });

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?code=test_code&state=state", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::bad_request);
}

TEST_F(SchwabOauthCallbackTest, MissingCodeReturnsBadRequest) {
  test_server server;
  test_client client{server.port};

  http::request<http::string_body> req{
      http::verb::get, "/schwab/oauth-callback?state=state", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::bad_request);
}

// MARK: GET /status

TEST_F(StatusTest, BoundPortMatchesConfiguredPort) {
  test_server server;
  EXPECT_EQ(server.service->bound_port(), server.port);
}

TEST_F(StatusTest, ReturnsOk) {
  test_server server;
  test_client client{server.port};

  http::request<http::string_body> req{http::verb::get, "/status", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::ok);
  EXPECT_EQ(res.body(), "OK\n");
}

// MARK: GET /schwab/status

TEST_F(SchwabStatusTest, ReturnsAuthenticationRequiredWhenNoToken) {
  test_server server;
  test_client client{server.port};

  ::absl::SetFlag(&FLAGS_schwab_auth_timeout, ::absl::Seconds(2));

  http::request<http::string_body> req{http::verb::get, "/schwab/status", 11};
  req.set(http::field::host, "127.0.0.1");

  http::write(client.stream, req);

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  http::read(client.stream, buffer, res);

  EXPECT_EQ(res.result(), http::status::ok);
  EXPECT_EQ(res.body(), "Authentication Required\n");
}

} // namespace
} // namespace howling
