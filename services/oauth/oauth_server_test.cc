#include "services/oauth/oauth_server.h"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <future>
#include <string>
#include <thread>
#include <utility>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ip/address.hpp"
#include "boost/asio/ip/tcp.hpp"
#include "boost/beast/core/error.hpp"
#include "boost/beast/core/flat_buffer.hpp"
#include "boost/beast/core/tcp_stream.hpp"
#include "boost/beast/http/field.hpp"
#include "boost/beast/http/message.hpp"
#include "boost/beast/http/read.hpp"
#include "boost/beast/http/status.hpp"
#include "boost/beast/http/string_body.hpp"
#include "boost/beast/http/verb.hpp"
#include "boost/beast/http/write.hpp"
#include "net/test_tls_cert.h"
#include "services/mock_database.h"
#include "services/mock_security.h"
#include "services/oauth/telegram_server_fake.h"
#include "services/security/certificate_bundle.h"
#include "signaling/cancellation.h"
#include "signaling/signal_handler.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);

namespace howling {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

constexpr seconds TEST_TIMEOUT{5};
constexpr milliseconds FAST_POLL_INTERVAL{10};

struct cancel_on_exit {
  cancellation& cancel;
  ~cancel_on_exit() { cancel.cancel(); }
};

class OauthServerTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!signal_handler::is_initialized()) signal_handler::initialize();
  }

  void SetUp() override {
    signal_handler::instance().reset_signal();
    net::testing::self_signed_cert cert = net::testing::make_self_signed_cert();
    ON_CALL(_security, create_certificate(_, _))
        .WillByDefault(Return(
            certificate_bundle{
                .certificate = cert.cert_pem,
                .private_key = cert.key_pem,
                .ca_chain = cert.cert_pem,
            }));
  }

  void TearDown() override { signal_handler::instance().reset_signal(); }

  NiceMock<mock_database> _db;
  NiceMock<mock_security_client> _security;
};

TEST_F(OauthServerTest, ExitsCleanlyOnSigterm) {
  std::promise<std::pair<int, std::uint16_t>> ready_promise;
  std::future<std::pair<int, std::uint16_t>> ready_future =
      ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_oauth_server(
        _db,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .http_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port, std::uint16_t http_port) {
           ready_promise.set_value({grpc_port, http_port});
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  const auto [grpc_port, http_port] = ready_future.get();
  EXPECT_GT(grpc_port, 0);
  EXPECT_GT(http_port, 0);

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

TEST_F(OauthServerTest, ExitsCleanlyOnSigint) {
  std::promise<std::pair<int, std::uint16_t>> ready_promise;
  std::future<std::pair<int, std::uint16_t>> ready_future =
      ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_oauth_server(
        _db,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .http_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port, std::uint16_t http_port) {
           ready_promise.set_value({grpc_port, http_port});
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  ready_future.get();

  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGINT);
}

TEST_F(OauthServerTest, HttpStatusWorksAndExitsCleanlyWithActiveConnection) {
  std::promise<std::pair<int, std::uint16_t>> ready_promise;
  std::future<std::pair<int, std::uint16_t>> ready_future =
      ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_oauth_server(
        _db,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .http_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port, std::uint16_t http_port) {
           ready_promise.set_value({grpc_port, http_port});
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  const auto [grpc_port, http_port] = ready_future.get();
  ASSERT_GT(grpc_port, 0);
  ASSERT_GT(http_port, 0);

  asio::io_context client_ioc;
  const asio::ip::tcp::endpoint endpoint{
      asio::ip::make_address("127.0.0.1"), http_port};

  // Keep an idle socket parked in http::async_read across SIGTERM so shutdown
  // verifies ioc.stop() exits immediately without waiting for the 60s timeout.
  asio::ip::tcp::socket idle_socket{client_ioc};
  idle_socket.connect(endpoint);
  ASSERT_TRUE(idle_socket.is_open());

  beast::tcp_stream status_stream{client_ioc};
  status_stream.connect(endpoint);
  http::request<http::string_body> request{
      http::verb::get, "/status", /*version=*/11};
  request.set(http::field::host, "127.0.0.1");
  http::write(status_stream, request);

  beast::flat_buffer buffer;
  http::response<http::string_body> response;
  http::read(status_stream, buffer, response);
  EXPECT_EQ(response.result(), http::status::ok);
  EXPECT_EQ(response.body(), "OK\n");

  beast::error_code close_error;
  status_stream.socket().shutdown(
      asio::ip::tcp::socket::shutdown_both, close_error);
  status_stream.close();

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);

  idle_socket.shutdown(asio::ip::tcp::socket::shutdown_both, close_error);
  idle_socket.close(close_error);
}

TEST_F(OauthServerTest, SkipsTelegramPollingWhenTelegramFlagsEmpty) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_telegram_bot_token, "");
  absl::SetFlag(&FLAGS_telegram_chat_id, "");

  std::promise<std::pair<int, std::uint16_t>> ready_promise;
  std::future<std::pair<int, std::uint16_t>> ready_future =
      ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_oauth_server(
        _db,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .http_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready =
             [&](int grpc_port, std::uint16_t http_port) {
               ready_promise.set_value({grpc_port, http_port});
             },
         .enable_telegram_polling = true});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  ready_future.get();

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
}

TEST_F(OauthServerTest, StartsAndStopsTelegramPollingWhenEnabled) {
  absl::FlagSaver flag_saver;
  oauth::telegram_server_fake telegram_server;
  telegram_server.set_hang_get_updates(true);
  telegram_server.start();

  std::promise<std::pair<int, std::uint16_t>> ready_promise;
  std::future<std::pair<int, std::uint16_t>> ready_future =
      ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_oauth_server(
        _db,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .http_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready =
             [&](int grpc_port, std::uint16_t http_port) {
               ready_promise.set_value({grpc_port, http_port});
             },
         .enable_telegram_polling = true});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  ready_future.get();

  // The poller attempts a TLS connection against the fake server (which uses a
  // self-signed cert) and should exit promptly upon SIGTERM.
  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
}

} // namespace
} // namespace howling
