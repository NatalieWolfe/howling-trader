#include "services/mcp/http_server.h"

#include <chrono>
#include <exception>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "boost/asio/io_context.hpp"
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
#include "services/mcp/dispatcher.h"
#include "gtest/gtest.h"

namespace howling::mcp {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;

class test_client {
public:
  explicit test_client(unsigned short port) : _stream(_io_context) {
    asio::ip::tcp::resolver resolver(_io_context);
    auto endpoints = resolver.resolve("127.0.0.1", std::to_string(port));
    _stream.connect(endpoints);
  }

  ~test_client() {
    beast::error_code ignore_error;
    _stream.socket().shutdown(
        asio::ip::tcp::socket::shutdown_both, ignore_error);
  }

  http::response<http::string_body>
  send(http::request<http::string_body> request) {
    request.set(http::field::host, "127.0.0.1");
    request.prepare_payload();
    http::write(_stream, request);

    http::response<http::string_body> response;
    http::read(_stream, _buffer, response);
    return response;
  }

private:
  asio::io_context _io_context;
  beast::tcp_stream _stream;
  beast::flat_buffer _buffer;
};

struct running_server {
  explicit running_server(
      const mcp_dispatcher& dispatcher, http_server_options options = {})
      : server(io_context, dispatcher, std::move(options)) {
    server.start();
    io_thread = std::jthread([this]() { io_context.run(); });
  }

  ~running_server() {
    server.stop();
    io_context.stop();
    if (io_thread.joinable()) io_thread.join();
  }

  unsigned short port() const { return server.bound_port(); }

  asio::io_context io_context;
  mcp_http_server server;
  std::jthread io_thread;
};

class McpHttpServerTest : public ::testing::Test {
protected:
  mcp_dispatcher dispatcher{
      server_info{.name = "test-mcp", .version = "0.1.0"}};
};

TEST_F(McpHttpServerTest, RejectsInvalidOptions) {
  asio::io_context io_context;

  http_server_options zero_workers;
  zero_workers.worker_threads = 0;
  EXPECT_THROW(
      mcp_http_server(io_context, dispatcher, zero_workers),
      std::invalid_argument);

  http_server_options zero_body_limit;
  zero_body_limit.max_body_bytes = 0;
  EXPECT_THROW(
      mcp_http_server(io_context, dispatcher, zero_body_limit),
      std::invalid_argument);

  http_server_options zero_timeout;
  zero_timeout.request_timeout = std::chrono::seconds(0);
  EXPECT_THROW(
      mcp_http_server(io_context, dispatcher, zero_timeout),
      std::invalid_argument);

  http_server_options negative_timeout;
  negative_timeout.request_timeout = std::chrono::seconds(-5);
  EXPECT_THROW(
      mcp_http_server(io_context, dispatcher, negative_timeout),
      std::invalid_argument);

  http_server_options hostname_bind_address;
  hostname_bind_address.bind_address = "localhost";
  EXPECT_THROW(
      mcp_http_server(io_context, dispatcher, hostname_bind_address),
      std::exception);
}

TEST_F(McpHttpServerTest, StatusAndUnknownPathEndpoints) {
  running_server server(dispatcher);
  // Duplicate start() calls must be safe no-ops.
  server.server.start();
  test_client client(server.port());

  const http::response<http::string_body> status_response = client.send(
      http::request<http::string_body>{http::verb::get, "/status", 11});
  EXPECT_EQ(status_response.result(), http::status::ok);
  EXPECT_EQ(status_response[http::field::content_type], "application/json");
  EXPECT_EQ(status_response.body(), R"({"status":"ok","active_sessions":1})");

  // Opening a second connection should be reflected in active_sessions.
  test_client second_client(server.port());
  const http::response<http::string_body> second_status = second_client.send(
      http::request<http::string_body>{http::verb::get, "/status", 11});
  EXPECT_EQ(second_status.result(), http::status::ok);
  EXPECT_EQ(second_status.body(), R"({"status":"ok","active_sessions":2})");

  const http::response<http::string_body> post_status_response = client.send(
      http::request<http::string_body>{http::verb::post, "/status", 11});
  EXPECT_EQ(post_status_response.result(), http::status::method_not_allowed);
  EXPECT_EQ(post_status_response[http::field::allow], "GET");

  const http::response<http::string_body> missing_response = client.send(
      http::request<http::string_body>{http::verb::get, "/unknown", 11});
  EXPECT_EQ(missing_response.result(), http::status::not_found);

  http::request<http::string_body> mcp_request{http::verb::post, "/mcp", 11};
  mcp_request.body() = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
  const http::response<http::string_body> mcp_response =
      client.send(mcp_request);
  EXPECT_EQ(mcp_response.result(), http::status::not_implemented);
}

TEST_F(McpHttpServerTest, KeepAliveSupportsSequentialRequestsAndLargeBodies) {
  running_server server(dispatcher);
  test_client client(server.port());

  // Send a payload larger than 8 KB to verify no 8 KB flat_buffer cap exists.
  const std::string large_body(16384, 'x');
  for (int i = 0; i < 3; ++i) {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.keep_alive(true);
    request.set(http::field::content_type, "application/json");
    request.body() = large_body;

    const http::response<http::string_body> response = client.send(request);
    EXPECT_EQ(response.result(), http::status::not_implemented);
  }
}

TEST_F(McpHttpServerTest, BodyExceedingLimitReturnsPayloadTooLarge) {
  http_server_options options;
  options.max_body_bytes = 128;
  running_server server(dispatcher, options);
  test_client client(server.port());

  http::request<http::string_body> request{http::verb::post, "/mcp", 11};
  request.body() = std::string(512, 'a');

  const http::response<http::string_body> response = client.send(request);
  EXPECT_EQ(response.result(), http::status::payload_too_large);
}

TEST_F(McpHttpServerTest, StopClosesOpenKeepAliveClientSoIoContextExits) {
  asio::io_context io_context;
  mcp_http_server server(io_context, dispatcher);
  server.start();

  std::promise<void> io_finished_promise;
  std::future<void> io_finished_future = io_finished_promise.get_future();
  std::jthread io_thread([&io_context, &io_finished_promise]() {
    io_context.run();
    io_finished_promise.set_value();
  });

  // Keep a persistent HTTP/1.1 connection open after completing a request.
  test_client keep_alive_client(server.bound_port());
  http::request<http::string_body> request{http::verb::post, "/mcp", 11};
  request.keep_alive(true);
  ASSERT_EQ(
      keep_alive_client.send(request).result(), http::status::not_implemented);

  // Stopping the server while io_context is still running must close the open
  // keep-alive session so io_context.run() exits without waiting for timeout.
  server.stop();
  EXPECT_EQ(
      io_finished_future.wait_for(std::chrono::seconds(5)),
      std::future_status::ready);
}

TEST_F(McpHttpServerTest, ConcurrentStopCallsCompleteCleanly) {
  asio::io_context io_context;
  mcp_http_server server(io_context, dispatcher);
  server.start();
  std::jthread io_thread([&io_context]() { io_context.run(); });

  std::vector<std::future<void>> stop_futures;
  stop_futures.reserve(4);
  for (int i = 0; i < 4; ++i) {
    stop_futures.push_back(
        std::async(std::launch::async, [&server]() { server.stop(); }));
  }

  for (std::future<void>& stop_future : stop_futures) {
    EXPECT_EQ(
        stop_future.wait_for(std::chrono::seconds(5)),
        std::future_status::ready);
  }

  io_context.stop();
}

} // namespace
} // namespace howling::mcp
