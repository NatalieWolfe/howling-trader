#include "api/schwab.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "api/schwab/connect.h"
#include "api/schwab/oauth.h"
#include "boost/asio/buffer.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ip/tcp.hpp"
#include "boost/asio/post.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast/core/buffers_to_string.hpp"
#include "boost/beast/core/error.hpp"
#include "boost/beast/core/flat_buffer.hpp"
#include "boost/beast/http.hpp"
#include "boost/beast/websocket.hpp"
#include "boost/beast/websocket/ssl.hpp"
#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "functional/retry.h"
#include "net/connect.h"
#include "net/test_tls_cert.h"
#include "services/authenticate.h"
#include "services/authenticate_test_utils.h"
#include "services/db/schema/auth_token.h"
#include "services/mock_database.h"
#include "services/mock_token_refresher.h"
#include "services/oauth/mock_auth_service.h"
#include "strings/json.h"
#include "strings/parse.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/json.h"

namespace howling::schwab {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
using namespace ::std::chrono_literals;

using server_ws =
    beast::websocket::stream<asio::ssl::stream<asio::ip::tcp::socket>>;

std::string serialize_json(const Json::Value& value) {
  Json::StreamWriterBuilder builder;
  builder["commentStyle"] = "None";
  builder["indentation"] = "";
  return Json::writeString(builder, value);
}

Json::Value read_json_frame(server_ws& ws) {
  beast::flat_buffer buffer;
  ws.read(buffer);
  return to_json(beast::buffers_to_string(buffer.cdata()));
}

void write_json_frame(server_ws& ws, const Json::Value& value) {
  ws.text(true);
  ws.write(asio::buffer(serialize_json(value)));
}

Json::Value make_response_envelope(
    const Json::Value& request, int code = 0, std::string_view message = "OK") {
  Json::Value entry{Json::objectValue};
  entry["service"] = request["service"];
  entry["requestid"] = request["requestid"];
  entry["command"] = request["command"];
  entry["content"] = Json::objectValue;
  entry["content"]["code"] = code;
  entry["content"]["msg"] = std::string{message};

  Json::Value root{Json::objectValue};
  root["response"] = Json::arrayValue;
  root["response"].append(std::move(entry));
  return root;
}

Json::Value
make_chart_message(std::string_view symbol_key, double close_price) {
  Json::Value candle{Json::objectValue};
  candle["key"] = std::string{symbol_key};
  candle["1"] = 1;
  candle["2"] = close_price - 1.0;
  candle["3"] = close_price + 1.0;
  candle["4"] = close_price - 2.0;
  candle["5"] = close_price;
  candle["6"] = 100.0;
  candle["7"] = Json::Int64{1700000040000};

  Json::Value datum{Json::objectValue};
  datum["service"] = "CHART_EQUITY";
  datum["content"] = Json::arrayValue;
  datum["content"].append(std::move(candle));

  Json::Value root{Json::objectValue};
  root["data"] = Json::arrayValue;
  root["data"].append(std::move(datum));
  return root;
}

Json::Value make_heartbeat_message() {
  Json::Value notify{Json::objectValue};
  notify["heartbeat"] = "1700000000000";
  Json::Value root{Json::objectValue};
  root["notify"] = Json::arrayValue;
  root["notify"].append(std::move(notify));
  return root;
}

Json::Value make_levelone_message(
    Json::Int64 timestamp_ms, std::vector<Json::Value> entries) {
  Json::Value datum{Json::objectValue};
  datum["service"] = "LEVELONE_EQUITIES";
  datum["timestamp"] = timestamp_ms;
  datum["content"] = Json::arrayValue;
  for (Json::Value& entry : entries) {
    datum["content"].append(std::move(entry));
  }

  Json::Value root{Json::objectValue};
  root["data"] = Json::arrayValue;
  root["data"].append(std::move(datum));
  return root;
}

class mock_schwab_server {
public:
  using session_handler =
      std::function<void(int, mock_schwab_server&, server_ws&)>;
  using decline_upgrade_predicate = std::function<bool(int)>;

  mock_schwab_server(
      const net::testing::self_signed_cert& cert,
      session_handler handler,
      decline_upgrade_predicate decline_upgrade = nullptr)
      : _ssl_ctx{asio::ssl::context::tls_server},
        _acceptor{
            _io_context,
            asio::ip::tcp::endpoint{asio::ip::make_address("127.0.0.1"), 0}},
        _handler{std::move(handler)},
        _decline_upgrade{std::move(decline_upgrade)} {
    _ssl_ctx.use_certificate_chain(asio::buffer(cert.cert_pem));
    _ssl_ctx.use_private_key(
        asio::buffer(cert.key_pem), asio::ssl::context::pem);
    _port = _acceptor.local_endpoint().port();
    _start_accept();
    _thread = std::jthread([this]() { _io_context.run(); });
  }

  ~mock_schwab_server() {
    stop();
    if (_thread.joinable()) _thread.join();
    _session_threads.clear();
  }

  void stop() {
    {
      std::lock_guard lock{_mutex};
      if (_stopping) return;
      _stopping = true;
    }
    _release_cv.notify_all();
    asio::post(_io_context, [this]() {
      beast::error_code ec;
      _acceptor.close(ec);
    });
  }

  [[nodiscard]] uint16_t port() const { return _port; }

  [[nodiscard]] bool is_stopping() const {
    std::lock_guard lock{_mutex};
    return _stopping;
  }

  void wait_until_stopped_or(std::chrono::milliseconds duration) {
    std::unique_lock lock{_mutex};
    _release_cv.wait_for(lock, duration, [this]() { return _stopping; });
  }

private:
  // Replies with HTTP 503 to a WebSocket upgrade request and holds the socket
  // open silently until stopped or the timeout expires.
  void _handle_declined_upgrade(
      asio::ssl::stream<asio::ip::tcp::socket>& tls_stream) {
    beast::flat_buffer buffer;
    beast::http::request<beast::http::string_body> req;
    beast::http::read(tls_stream, buffer, req);
    beast::http::response<beast::http::string_body> res{
        beast::http::status::service_unavailable, req.version()};
    res.set(beast::http::field::content_type, "text/plain");
    res.keep_alive(true);
    res.body() = "Service Unavailable";
    res.prepare_payload();
    beast::http::write(tls_stream, res);
    wait_until_stopped_or(5s);
  }

  void _start_accept() {
    _acceptor.async_accept(
        [this](beast::error_code ec, asio::ip::tcp::socket socket) {
          if (ec || is_stopping()) return;
          int current_index = _connection_index++;
          _session_threads.emplace_back(
              [this, current_index, sock = std::move(socket)]() mutable {
                try {
                  asio::ssl::stream<asio::ip::tcp::socket> tls_stream{
                      std::move(sock), _ssl_ctx};
                  tls_stream.handshake(asio::ssl::stream_base::server);
                  if (_decline_upgrade && _decline_upgrade(current_index)) {
                    _handle_declined_upgrade(tls_stream);
                    return;
                  }
                  server_ws ws{std::move(tls_stream)};
                  ws.accept();
                  _handler(current_index, *this, ws);
                } catch (...) {
                  // Expected when the client disconnects, times out, or stops.
                }
              });
          _start_accept();
        });
  }

  asio::io_context _io_context;
  asio::ssl::context _ssl_ctx;
  asio::ip::tcp::acceptor _acceptor;
  uint16_t _port = 0;
  int _connection_index = 0;
  session_handler _handler;
  decline_upgrade_predicate _decline_upgrade;
  mutable std::mutex _mutex;
  std::condition_variable _release_cv;
  bool _stopping = false;
  std::vector<std::jthread> _session_threads;
  std::jthread _thread;
};

streamer_session_info
make_test_session(uint16_t port, std::string bearer_token) {
  return streamer_session_info{
      .socket_url =
          {.service = std::to_string(port),
           .host = "127.0.0.1",
           .target = "/ws"},
      .customer_id = "cust-1",
      .correlation_id = "corr-1",
      .channel = "N9",
      .function_id = "APIAPP",
      .bearer_token = std::move(bearer_token),
  };
}

TEST(SchwabStreamTest, SilentPeerTriggersTimeoutAndAutoReconnects) {
  auto cert = net::testing::make_self_signed_cert();

  std::mutex recorded_mutex;
  std::vector<std::string> login_tokens;
  std::vector<std::string> subscribed_services;
  std::vector<double> received_closes;
  std::condition_variable data_cv;

  mock_schwab_server server{
      cert, [&](int conn_index, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        ASSERT_EQ(login["service"].asString(), "ADMIN");
        ASSERT_EQ(login["command"].asString(), "LOGIN");
        {
          std::lock_guard lock{recorded_mutex};
          login_tokens.push_back(
              login["parameters"]["Authorization"].asString());
        }
        write_json_frame(ws, make_response_envelope(login));

        // Receive CHART_EQUITY and LEVELONE_EQUITIES ADD commands.
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          {
            std::lock_guard lock{recorded_mutex};
            subscribed_services.push_back(
                sub["service"].asString() + ":" +
                sub["parameters"]["keys"].asString());
          }
          write_json_frame(ws, make_response_envelope(sub));
        }

        if (conn_index == 0) {
          write_json_frame(ws, make_chart_message("AAPL", 101.5));
          // Simulate a half-open socket: stay silent past read_timeout.
          srv.wait_until_stopped_or(5s);
        } else {
          write_json_frame(ws, make_chart_message("AAPL", 202.5));
          srv.wait_until_stopped_or(5s);
        }
      }};

  std::atomic_int token_counter = 0;
  scoped_streamer_session_provider session_guard{[&]() {
    int next_id = ++token_counter;
    return make_test_session(server.port(), "token-" + std::to_string(next_id));
  }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 150ms,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 20ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    {
      std::lock_guard lock{recorded_mutex};
      received_closes.push_back(candle.close());
    }
    data_cv.notify_all();
  });

  std::jthread worker([&]() {
    schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  });

  {
    std::unique_lock lock{recorded_mutex};
    ASSERT_TRUE(data_cv.wait_for(
        lock, 5s, [&]() { return received_closes.size() >= 2; }));
  }

  schwab_stream.stop();
  server.stop();

  std::lock_guard lock{recorded_mutex};
  ASSERT_GE(login_tokens.size(), 2u);
  EXPECT_EQ(login_tokens[0], "token-1");
  EXPECT_EQ(login_tokens[1], "token-2");
  EXPECT_EQ(received_closes[0], 101.5);
  EXPECT_EQ(received_closes[1], 202.5);
  // Both connections must have subscribed CHART_EQUITY and LEVELONE_EQUITIES.
  ASSERT_GE(subscribed_services.size(), 4u);
  EXPECT_EQ(subscribed_services[0], "CHART_EQUITY:AAPL");
  EXPECT_EQ(subscribed_services[1], "LEVELONE_EQUITIES:AAPL");
  EXPECT_EQ(subscribed_services[2], "CHART_EQUITY:AAPL");
  EXPECT_EQ(subscribed_services[3], "LEVELONE_EQUITIES:AAPL");
}

TEST(SchwabStreamTest, AbruptDropReconnectsWithBackoffAndResubscribes) {
  auto cert = net::testing::make_self_signed_cert();

  std::mutex recorded_mutex;
  std::vector<std::string> second_conn_subscriptions;
  std::vector<double> received_closes;
  std::condition_variable data_cv;

  mock_schwab_server server{
      cert, [&](int conn_index, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));

        // Initial connection calls add_symbol twice (4 commands); reconnect
        // batches both symbols into one command per service (2 commands).
        int expected_sub_commands = (conn_index == 0) ? 4 : 2;
        for (int i = 0; i < expected_sub_commands; ++i) {
          Json::Value sub = read_json_frame(ws);
          if (conn_index == 1) {
            std::lock_guard lock{recorded_mutex};
            second_conn_subscriptions.push_back(
                sub["service"].asString() + ":" +
                sub["parameters"]["keys"].asString());
          }
          write_json_frame(ws, make_response_envelope(sub));
        }

        if (conn_index == 0) {
          write_json_frame(ws, make_chart_message("AAPL", 150.0));
          // Drop the TCP socket abruptly without a WebSocket close frame.
          beast::error_code ec;
          ws.next_layer().next_layer().shutdown(
              asio::ip::tcp::socket::shutdown_send, ec);
          ws.next_layer().next_layer().close(ec);
        } else {
          write_json_frame(ws, make_chart_message("NVDA", 350.0));
          srv.wait_until_stopped_or(5s);
        }
      }};

  std::atomic_int provider_calls = 0;
  scoped_streamer_session_provider session_guard{[&]() {
    int call = ++provider_calls;
    // Fail three reconnect attempts to verify exponential backoff retry:
    // 25ms + 50ms + 100ms = 175ms.
    if (call == 2 || call == 3 || call == 4) {
      throw std::runtime_error("Simulated temporary network outage.");
    }
    return make_test_session(server.port(), "token-" + std::to_string(call));
  }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 2s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 25ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    {
      std::lock_guard lock{recorded_mutex};
      received_closes.push_back(candle.close());
    }
    data_cv.notify_all();
  });

  auto started = std::chrono::steady_clock::now();
  std::jthread worker([&]() {
    schwab_stream.start([&]() {
      schwab_stream.add_symbol(stock::AAPL);
      schwab_stream.add_symbol(stock::NVDA);
    });
  });

  {
    std::unique_lock lock{recorded_mutex};
    ASSERT_TRUE(data_cv.wait_for(
        lock, 5s, [&]() { return received_closes.size() >= 2; }));
  }
  auto elapsed = std::chrono::steady_clock::now() - started;

  schwab_stream.stop();
  server.stop();

  // Backoff across 3 failed reconnect attempts: 25ms + 50ms + 100ms = 175ms.
  EXPECT_GE(elapsed, 120ms);
  EXPECT_GE(provider_calls.load(), 5);

  std::lock_guard lock{recorded_mutex};
  EXPECT_EQ(received_closes[0], 150.0);
  EXPECT_EQ(received_closes[1], 350.0);
  ASSERT_EQ(second_conn_subscriptions.size(), 2u);
  EXPECT_EQ(second_conn_subscriptions[0], "CHART_EQUITY:AAPL,NVDA");
  EXPECT_EQ(second_conn_subscriptions[1], "LEVELONE_EQUITIES:AAPL,NVDA");
}

TEST(SchwabStreamTest, HeartbeatsKeepConnectionAlivePastReadTimeout) {
  auto cert = net::testing::make_self_signed_cert();

  std::atomic_int connection_count = 0;
  std::mutex data_mutex;
  std::condition_variable data_cv;
  bool candle_received = false;

  mock_schwab_server server{
      cert, [&](int, mock_schwab_server& srv, server_ws& ws) {
        ++connection_count;
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        // Send heartbeats faster than the 180ms read timeout for 400ms total.
        for (int i = 0; i < 8 && !srv.is_stopping(); ++i) {
          std::this_thread::sleep_for(50ms);
          write_json_frame(ws, make_heartbeat_message());
        }
        write_json_frame(ws, make_chart_message("AAPL", 123.45));
        srv.wait_until_stopped_or(5s);
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 180ms,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 20ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle) {
    {
      std::lock_guard lock{data_mutex};
      candle_received = true;
    }
    data_cv.notify_all();
  });

  std::jthread worker([&]() {
    schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  });

  {
    std::unique_lock lock{data_mutex};
    ASSERT_TRUE(data_cv.wait_for(lock, 5s, [&]() { return candle_received; }));
  }

  schwab_stream.stop();
  server.stop();

  EXPECT_EQ(connection_count.load(), 1);
}

TEST(SchwabStreamTest, StopUnblocksSilentPeerReadWithoutHanging) {
  auto cert = net::testing::make_self_signed_cert();

  std::mutex ready_mutex;
  std::condition_variable ready_cv;
  bool subscribed = false;

  mock_schwab_server server{
      cert, [&](int, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }
        {
          std::lock_guard lock{ready_mutex};
          subscribed = true;
        }
        ready_cv.notify_all();
        // Remain completely silent with a 30s client read timeout.
        srv.wait_until_stopped_or(30s);
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 30s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 1s,
           .maximum_delay = 10s,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  std::jthread worker([&]() {
    schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  });

  {
    std::unique_lock lock{ready_mutex};
    ASSERT_TRUE(ready_cv.wait_for(lock, 5s, [&]() { return subscribed; }));
  }
  // Allow the worker thread to enter the blocking read on the silent socket.
  std::this_thread::sleep_for(50ms);
  EXPECT_TRUE(schwab_stream.is_running());

  auto stop_started = std::chrono::steady_clock::now();
  schwab_stream.stop();
  auto stop_elapsed = std::chrono::steady_clock::now() - stop_started;

  EXPECT_LT(stop_elapsed, 2s);
  EXPECT_FALSE(schwab_stream.is_running());
  server.stop();
}

TEST(SchwabStreamTest, StopInterruptsReconnectBackoffImmediately) {
  std::mutex attempt_mutex;
  std::condition_variable attempt_cv;
  bool first_attempt_failed = false;

  scoped_streamer_session_provider session_guard{
      [&]() -> streamer_session_info {
        {
          std::lock_guard lock{attempt_mutex};
          first_attempt_failed = true;
        }
        attempt_cv.notify_all();
        throw std::runtime_error("Simulated offline network.");
      }};

  stream_options options{
      .reconnect_backoff =
          {.initial_delay = 30s,
           .maximum_delay = 60s,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  std::jthread worker([&]() { schwab_stream.start(); });

  {
    std::unique_lock lock{attempt_mutex};
    ASSERT_TRUE(
        attempt_cv.wait_for(lock, 5s, [&]() { return first_attempt_failed; }));
  }
  std::this_thread::sleep_for(50ms);

  auto stop_started = std::chrono::steady_clock::now();
  schwab_stream.stop();
  auto stop_elapsed = std::chrono::steady_clock::now() - stop_started;

  EXPECT_LT(stop_elapsed, 2s);
  EXPECT_FALSE(schwab_stream.is_running());
}

TEST(SchwabStreamTest, StartAfterStopThrowsRuntimeError) {
  stream stopped_stream{stream_options{}};
  EXPECT_NO_THROW(stopped_stream.stop());
  EXPECT_NO_THROW(stopped_stream.stop());
  EXPECT_THROW(stopped_stream.start(), std::runtime_error);
}

TEST(SchwabStreamTest, StopIsIdempotentAndSafeFromChartCallback) {
  auto cert = net::testing::make_self_signed_cert();
  mock_schwab_server server{
      cert, [&](int, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        write_json_frame(ws, make_chart_message("AAPL", 99.0));
        srv.wait_until_stopped_or(5s);
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 5s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
  };

  stream callback_stream{std::move(options)};
  bool invoked = false;
  callback_stream.on_chart([&](stock::Symbol, Candle) {
    invoked = true;
    callback_stream.stop();
  });

  callback_stream.start();
  EXPECT_TRUE(invoked);
  EXPECT_FALSE(callback_stream.is_running());
  server.stop();
}

TEST(
    SchwabStreamTest,
    OnMarketParsesPartialDeltaFramesWithoutZeroingMissingFields) {
  auto cert = net::testing::make_self_signed_cert();

  std::mutex recorded_mutex;
  std::condition_variable data_cv;
  std::vector<Market> received_markets;

  mock_schwab_server server{
      cert, [&](int, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        Json::Value snapshot{Json::objectValue};
        snapshot["key"] = "MSFT";
        snapshot["1"] = 450.0;
        snapshot["2"] = 451.0;
        snapshot["3"] = 450.5;
        snapshot["4"] = 2;
        snapshot["5"] = 3;
        snapshot["9"] = 10;
        write_json_frame(
            ws, make_levelone_message(1700000001000, {std::move(snapshot)}));

        Json::Value lots_delta{Json::objectValue};
        lots_delta["key"] = "MSFT";
        lots_delta["4"] = 5;
        lots_delta["9"] = 12.0;
        write_json_frame(
            ws, make_levelone_message(1700000002000, {std::move(lots_delta)}));

        Json::Value price_delta{Json::objectValue};
        price_delta["key"] = "MSFT";
        price_delta["1"] = 451.25;
        write_json_frame(
            ws, make_levelone_message(1700000003000, {std::move(price_delta)}));

        Json::Value bool_delta{Json::objectValue};
        bool_delta["key"] = "MSFT";
        bool_delta["1"] = true;
        bool_delta["2"] = false;
        bool_delta["3"] = true;
        bool_delta["4"] = true;
        bool_delta["5"] = false;
        bool_delta["9"] = true;
        write_json_frame(
            ws, make_levelone_message(1700000004000, {std::move(bool_delta)}));

        srv.wait_until_stopped_or(5s);
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 5s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_market([&](stock::Symbol, Market market) {
    {
      std::lock_guard lock{recorded_mutex};
      received_markets.push_back(std::move(market));
    }
    data_cv.notify_all();
  });

  std::jthread worker([&]() {
    schwab_stream.start([&]() { schwab_stream.add_symbol(stock::MSFT); });
  });

  {
    std::unique_lock lock{recorded_mutex};
    ASSERT_TRUE(data_cv.wait_for(
        lock, 5s, [&]() { return received_markets.size() >= 4; }));
  }

  schwab_stream.stop();
  server.stop();

  std::lock_guard lock{recorded_mutex};
  ASSERT_EQ(received_markets.size(), 4u);

  EXPECT_EQ(received_markets[0].symbol(), stock::MSFT);
  EXPECT_DOUBLE_EQ(received_markets[0].bid(), 450.0);
  EXPECT_EQ(received_markets[0].bid_lots(), 2);
  EXPECT_DOUBLE_EQ(received_markets[0].ask(), 451.0);
  EXPECT_EQ(received_markets[0].ask_lots(), 3);
  EXPECT_DOUBLE_EQ(received_markets[0].last(), 450.5);
  EXPECT_EQ(received_markets[0].last_lots(), 10);

  EXPECT_EQ(received_markets[1].symbol(), stock::MSFT);
  EXPECT_DOUBLE_EQ(received_markets[1].bid(), 0.0);
  EXPECT_EQ(received_markets[1].bid_lots(), 5);
  EXPECT_DOUBLE_EQ(received_markets[1].ask(), 0.0);
  EXPECT_EQ(received_markets[1].ask_lots(), 0);
  EXPECT_DOUBLE_EQ(received_markets[1].last(), 0.0);
  EXPECT_EQ(received_markets[1].last_lots(), 12);

  EXPECT_EQ(received_markets[2].symbol(), stock::MSFT);
  EXPECT_DOUBLE_EQ(received_markets[2].bid(), 451.25);
  EXPECT_EQ(received_markets[2].bid_lots(), 0);
  EXPECT_DOUBLE_EQ(received_markets[2].ask(), 0.0);
  EXPECT_EQ(received_markets[2].ask_lots(), 0);
  EXPECT_DOUBLE_EQ(received_markets[2].last(), 0.0);
  EXPECT_EQ(received_markets[2].last_lots(), 0);

  EXPECT_EQ(received_markets[3].symbol(), stock::MSFT);
  EXPECT_DOUBLE_EQ(received_markets[3].bid(), 0.0);
  EXPECT_EQ(received_markets[3].bid_lots(), 0);
  EXPECT_DOUBLE_EQ(received_markets[3].ask(), 0.0);
  EXPECT_EQ(received_markets[3].ask_lots(), 0);
  EXPECT_DOUBLE_EQ(received_markets[3].last(), 0.0);
  EXPECT_EQ(received_markets[3].last_lots(), 0);
}

TEST(SchwabStreamTest, DeclinedUpgradeOnReconnectRecoversWithBackoff) {
  auto cert = net::testing::make_self_signed_cert();

  std::mutex recorded_mutex;
  std::vector<double> received_closes;
  std::condition_variable data_cv;
  std::atomic_int declined_count = 0;

  mock_schwab_server server{
      cert,
      [&](int conn_index, mock_schwab_server& srv, server_ws& ws) {
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        if (conn_index == 0) {
          write_json_frame(ws, make_chart_message("AAPL", 101.5));
          // Drop the TCP socket to trigger reconnect.
          beast::error_code ec;
          ws.next_layer().next_layer().shutdown(
              asio::ip::tcp::socket::shutdown_send, ec);
          ws.next_layer().next_layer().close(ec);
        } else {
          write_json_frame(ws, make_chart_message("AAPL", 202.5));
          srv.wait_until_stopped_or(5s);
        }
      },
      [&](int conn_index) {
        if (conn_index == 1) {
          ++declined_count;
          return true;
        }
        return false;
      }};

  std::atomic_int session_calls = 0;
  scoped_streamer_session_provider session_guard{[&]() {
    int next_id = ++session_calls;
    return make_test_session(server.port(), "token-" + std::to_string(next_id));
  }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 2s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 25ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    {
      std::lock_guard lock{recorded_mutex};
      received_closes.push_back(candle.close());
    }
    data_cv.notify_all();
  });

  const std::chrono::steady_clock::time_point started =
      std::chrono::steady_clock::now();
  std::jthread worker([&]() {
    schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  });

  {
    std::unique_lock lock{recorded_mutex};
    ASSERT_TRUE(data_cv.wait_for(
        lock, 5s, [&]() { return received_closes.size() >= 2; }));
  }
  const std::chrono::steady_clock::duration elapsed =
      std::chrono::steady_clock::now() - started;

  schwab_stream.stop();
  server.stop();

  // Recovery must not stall for the 5s write_timeout during cleanup.
  EXPECT_LT(elapsed, 3s);
  EXPECT_EQ(declined_count.load(), 1);
  EXPECT_GE(session_calls.load(), 3);

  std::lock_guard lock{recorded_mutex};
  ASSERT_GE(received_closes.size(), 2u);
  EXPECT_EQ(received_closes[0], 101.5);
  EXPECT_EQ(received_closes[1], 202.5);
}

TEST(SchwabStreamTest, CleanCloseExitsWithoutReconnectingWhenPredicateIsTrue) {
  auto cert = net::testing::make_self_signed_cert();

  std::atomic_int connection_count = 0;
  std::vector<double> received_closes;

  mock_schwab_server server{
      cert, [&](int, mock_schwab_server&, server_ws& ws) {
        ++connection_count;
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        write_json_frame(ws, make_chart_message("AAPL", 101.5));
        ws.close(beast::websocket::close_code::normal);
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 2s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 20ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
      .should_exit_on_close = []() { return true; },
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    received_closes.push_back(candle.close());
  });

  schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  server.stop();

  EXPECT_FALSE(schwab_stream.is_running());
  EXPECT_EQ(connection_count.load(), 1);
  ASSERT_EQ(received_closes.size(), 1u);
  EXPECT_EQ(received_closes[0], 101.5);
}

TEST(SchwabStreamTest, CleanCloseReconnectsWhilePredicateReturnsFalse) {
  auto cert = net::testing::make_self_signed_cert();

  std::atomic_int connection_count = 0;
  std::atomic_bool allow_exit = false;
  std::vector<double> received_closes;

  mock_schwab_server server{
      cert, [&](int conn_index, mock_schwab_server&, server_ws& ws) {
        ++connection_count;
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        if (conn_index == 0) {
          write_json_frame(ws, make_chart_message("AAPL", 101.5));
          ws.close(beast::websocket::close_code::normal);
        } else {
          allow_exit.store(true);
          write_json_frame(ws, make_chart_message("AAPL", 202.5));
          ws.close(beast::websocket::close_code::normal);
        }
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 2s,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 20ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
      .should_exit_on_close = [&]() { return allow_exit.load(); },
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    received_closes.push_back(candle.close());
  });

  schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  server.stop();

  EXPECT_FALSE(schwab_stream.is_running());
  EXPECT_EQ(connection_count.load(), 2);
  ASSERT_EQ(received_closes.size(), 2u);
  EXPECT_EQ(received_closes[0], 101.5);
  EXPECT_EQ(received_closes[1], 202.5);
}

TEST(
    SchwabStreamTest,
    AbruptDropAndTimeoutStillReconnectWhenCleanClosePredicateIsTrue) {
  auto cert = net::testing::make_self_signed_cert();

  std::atomic_int connection_count = 0;
  std::vector<double> received_closes;

  mock_schwab_server server{
      cert, [&](int conn_index, mock_schwab_server& srv, server_ws& ws) {
        ++connection_count;
        Json::Value login = read_json_frame(ws);
        write_json_frame(ws, make_response_envelope(login));
        for (int i = 0; i < 2; ++i) {
          Json::Value sub = read_json_frame(ws);
          write_json_frame(ws, make_response_envelope(sub));
        }

        if (conn_index == 0) {
          write_json_frame(ws, make_chart_message("AAPL", 101.5));
          // Drop TCP abruptly without sending a WebSocket close frame.
          beast::error_code ec;
          ws.next_layer().next_layer().shutdown(
              asio::ip::tcp::socket::shutdown_send, ec);
          ws.next_layer().next_layer().close(ec);
        } else if (conn_index == 1) {
          write_json_frame(ws, make_chart_message("AAPL", 202.5));
          // Stay silent past read_timeout to trigger a timeout reconnect.
          srv.wait_until_stopped_or(5s);
        } else {
          write_json_frame(ws, make_chart_message("AAPL", 303.5));
          ws.close(beast::websocket::close_code::normal);
        }
      }};

  scoped_streamer_session_provider session_guard{
      [&]() { return make_test_session(server.port(), "token-1"); }};

  stream_options options{
      .websocket_options =
          {.connect_timeout = 5s,
           .read_timeout = 150ms,
           .write_timeout = 5s,
           .ca_cert_pem = cert.cert_pem},
      .reconnect_backoff =
          {.initial_delay = 20ms,
           .maximum_delay = 100ms,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0},
      .should_exit_on_close = []() { return true; },
  };

  stream schwab_stream{std::move(options)};
  schwab_stream.on_chart([&](stock::Symbol, Candle candle) {
    received_closes.push_back(candle.close());
  });

  schwab_stream.start([&]() { schwab_stream.add_symbol(stock::AAPL); });
  server.stop();

  EXPECT_FALSE(schwab_stream.is_running());
  EXPECT_EQ(connection_count.load(), 3);
  ASSERT_EQ(received_closes.size(), 3u);
  EXPECT_EQ(received_closes[0], 101.5);
  EXPECT_EQ(received_closes[1], 202.5);
  EXPECT_EQ(received_closes[2], 303.5);
}

class fake_schwab_http_server {
public:
  fake_schwab_http_server()
      : _acceptor(_ioc, {asio::ip::make_address("127.0.0.1"), 0}),
        _ssl_ctx(asio::ssl::context::tlsv12_server) {
    _port = _acceptor.local_endpoint().port();
    net::testing::self_signed_cert cert = net::testing::make_self_signed_cert();
    _ca_cert_pem = cert.cert_pem;
    _ssl_ctx.use_certificate_chain(asio::buffer(cert.cert_pem));
    _ssl_ctx.use_private_key(
        asio::buffer(cert.key_pem), asio::ssl::context::pem);
  }

  ~fake_schwab_http_server() {
    _stopped.store(true);
    beast::error_code ec;
    _acceptor.cancel(ec);
    _acceptor.close(ec);
    asio::ip::tcp::socket wake_socket(_ioc);
    wake_socket.connect({asio::ip::make_address("127.0.0.1"), _port}, ec);
    if (_server_thread.joinable()) _server_thread.join();
  }

  // Starts accepting TLS HTTP/1.1 connections on a background thread.
  void start() {
    _server_thread = std::jthread([this]() {
      while (!_stopped.load()) {
        beast::error_code ec;
        asio::ip::tcp::socket socket(_ioc);
        _acceptor.accept(socket, ec);
        if (ec || _stopped.load()) return;

        asio::ssl::stream<asio::ip::tcp::socket> stream(
            std::move(socket), _ssl_ctx);
        stream.handshake(asio::ssl::stream_base::server, ec);
        if (ec) continue;

        beast::flat_buffer buffer;
        while (!_stopped.load()) {
          beast::http::request<beast::http::string_body> req;
          beast::http::read(stream, buffer, req, ec);
          if (ec) break;

          beast::http::response<beast::http::string_body> res;
          {
            std::lock_guard<std::mutex> lock(_mutex);
            _last_target = std::string{req.target()};
            _last_authorization =
                std::string{req[beast::http::field::authorization]};
            res = beast::http::response<beast::http::string_body>{
                _response_status, req.version()};
            res.set(beast::http::field::content_type, "application/json");
            res.keep_alive(req.keep_alive());
            res.body() = _response_body;
          }
          res.prepare_payload();
          beast::http::write(stream, res, ec);
          if (ec || !req.keep_alive()) break;
        }
        stream.shutdown(ec);
      }
    });
  }

  // Sets the HTTP status and body returned for subsequent requests.
  void set_response(
      std::string body, beast::http::status status = beast::http::status::ok) {
    std::lock_guard<std::mutex> lock(_mutex);
    _response_body = std::move(body);
    _response_status = status;
  }

  [[nodiscard]] unsigned short port() const { return _port; }
  [[nodiscard]] const std::string& ca_cert_pem() const { return _ca_cert_pem; }

  [[nodiscard]] std::string last_target() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _last_target;
  }

  [[nodiscard]] std::string last_authorization() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _last_authorization;
  }

private:
  asio::io_context _ioc;
  asio::ip::tcp::acceptor _acceptor;
  asio::ssl::context _ssl_ctx;
  unsigned short _port = 0;
  std::string _ca_cert_pem;
  mutable std::mutex _mutex;
  std::string _response_body = "{}";
  beast::http::status _response_status = beast::http::status::ok;
  std::string _last_target;
  std::string _last_authorization;
  std::atomic<bool> _stopped = false;
  std::jthread _server_thread;
};

class SchwabMarketHoursTest : public ::testing::Test {
protected:
  void SetUp() override {
    ON_CALL(_db, get_auth_token(::testing::_)).WillByDefault([]() {
      std::promise<std::optional<storage::auth_token>> p;
      p.set_value(
          storage::auth_token{
              .service_name = "schwab", .refresh_token = "test_refresh_token"});
      return p.get_future();
    });
    auto refresher =
        std::make_unique<::testing::NiceMock<mock_token_refresher>>();
    ON_CALL(*refresher, refresh_tokens(::testing::_))
        .WillByDefault(
            ::testing::Return(
                oauth_tokens{
                    .access_token = "test_bearer_token",
                    .refresh_token = "test_refresh_token",
                    .expires_in = 1800}));
    auto stub = std::make_unique<::testing::NiceMock<mock_auth_service_stub>>();
    _token_manager = std::make_unique<token_manager>(
        std::move(stub), _db, std::move(refresher));
    set_test_token_manager(*_token_manager);

    _server.start();
    _api = std::make_unique<api_connection>(net::make_connection(
        {.service = std::to_string(_server.port()),
         .host = "127.0.0.1",
         .target = "/"},
        _server.ca_cert_pem()));
  }

  void TearDown() override {
    _api.reset();
    clear_test_token_manager();
    _token_manager.reset();
  }

  // Configures the fake Schwab server response and invokes
  // `api_connection::get_equity_market_hours`.
  market_hours fetch_hours(
      std::string_view market_date,
      std::string response_body,
      beast::http::status status = beast::http::status::ok) {
    _server.set_response(std::move(response_body), status);
    return _api->get_equity_market_hours(market_date);
  }

  ::testing::NiceMock<mock_database> _db;
  std::unique_ptr<token_manager> _token_manager;
  fake_schwab_http_server _server;
  std::unique_ptr<api_connection> _api;
};

TEST_F(SchwabMarketHoursTest, RejectsNullConnection) {
  EXPECT_THROW((void)api_connection(nullptr), std::invalid_argument);
}

TEST_F(SchwabMarketHoursTest, ParsesOpenRegularMarketDay) {
  const market_hours hours = fetch_hours("2026-03-16", R"json({
    "equity": {
      "EQ": {
        "date": "2026-03-16",
        "marketType": "EQUITY",
        "product": "EQ",
        "isOpen": true,
        "sessionHours": {
          "preMarket": [
            {
              "start": "2026-03-16T07:00:00-04:00",
              "end": "2026-03-16T09:30:00-04:00"
            }
          ],
          "regularMarket": [
            {
              "start": "2026-03-16T09:30:00-04:00",
              "end": "2026-03-16T16:00:00-04:00"
            }
          ],
          "postMarket": [
            {
              "start": "2026-03-16T16:00:00-04:00",
              "end": "2026-03-16T18:00:00-04:00"
            },
            {
              "start": "2026-03-16T18:00:00-04:00",
              "end": "2026-03-16T20:00:00-04:00"
            }
          ]
        }
      }
    }
  })json");

  EXPECT_EQ(
      _server.last_target(), "/marketdata/v1/markets/equity?date=2026-03-16");
  EXPECT_EQ(_server.last_authorization(), "Bearer test_bearer_token");
  EXPECT_EQ(hours.market_date, "2026-03-16");
  EXPECT_TRUE(hours.is_open());
  ASSERT_TRUE(hours.pre_market_opened_at.has_value());
  ASSERT_TRUE(hours.market_opened_at.has_value());
  ASSERT_TRUE(hours.market_closed_at.has_value());
  ASSERT_TRUE(hours.after_hours_closed_at.has_value());
  EXPECT_EQ(*hours.pre_market_opened_at, parse_iso8601("2026-03-16T11:00:00Z"));
  EXPECT_EQ(*hours.market_opened_at, parse_iso8601("2026-03-16T13:30:00Z"));
  EXPECT_EQ(*hours.market_closed_at, parse_iso8601("2026-03-16T20:00:00Z"));
  EXPECT_EQ(
      *hours.after_hours_closed_at, parse_iso8601("2026-03-17T00:00:00Z"));
}

TEST_F(SchwabMarketHoursTest, FallsBackFromEqToEquityAndFirstMember) {
  const market_hours equity_hours = fetch_hours("2026-03-16", R"json({
    "equity": {
      "equity": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-03-16T09:30:00-04:00",
              "end": "2026-03-16T16:00:00-04:00"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_TRUE(equity_hours.is_open());
  ASSERT_TRUE(equity_hours.market_opened_at.has_value());
  EXPECT_EQ(
      *equity_hours.market_opened_at, parse_iso8601("2026-03-16T13:30:00Z"));

  const market_hours fallback_hours = fetch_hours("2026-03-16", R"json({
    "equity": {
      "EQUITY": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-03-16T09:30:00-04:00",
              "end": "2026-03-16T16:00:00-04:00"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_TRUE(fallback_hours.is_open());
  ASSERT_TRUE(fallback_hours.market_closed_at.has_value());
  EXPECT_EQ(
      *fallback_hours.market_closed_at, parse_iso8601("2026-03-16T20:00:00Z"));
}

TEST_F(SchwabMarketHoursTest, ParsesEarlyCloseHalfDay) {
  const market_hours hours = fetch_hours("2026-11-27", R"json({
    "equity": {
      "EQ": {
        "date": "2026-11-27",
        "isOpen": true,
        "sessionHours": {
          "preMarket": [
            {
              "start": "2026-11-27T07:00:00-05:00",
              "end": "2026-11-27T09:30:00-05:00"
            }
          ],
          "regularMarket": [
            {
              "start": "2026-11-27T09:30:00-05:00",
              "end": "2026-11-27T13:00:00-05:00"
            }
          ],
          "postMarket": [
            {
              "start": "2026-11-27T13:00:00-05:00",
              "end": "2026-11-27T17:00:00-05:00"
            }
          ]
        }
      }
    }
  })json");

  EXPECT_EQ(hours.market_date, "2026-11-27");
  EXPECT_TRUE(hours.is_open());
  ASSERT_TRUE(hours.pre_market_opened_at.has_value());
  ASSERT_TRUE(hours.market_opened_at.has_value());
  ASSERT_TRUE(hours.market_closed_at.has_value());
  ASSERT_TRUE(hours.after_hours_closed_at.has_value());
  EXPECT_EQ(*hours.pre_market_opened_at, parse_iso8601("2026-11-27T12:00:00Z"));
  EXPECT_EQ(*hours.market_opened_at, parse_iso8601("2026-11-27T14:30:00Z"));
  EXPECT_EQ(*hours.market_closed_at, parse_iso8601("2026-11-27T18:00:00Z"));
  EXPECT_EQ(
      *hours.after_hours_closed_at, parse_iso8601("2026-11-27T22:00:00Z"));
}

TEST_F(SchwabMarketHoursTest, ParsesClosedHoliday) {
  const market_hours hours = fetch_hours("2026-12-25", R"json({
    "equity": {
      "equity": {
        "date": "2026-12-25",
        "marketType": "EQUITY",
        "product": "equity",
        "isOpen": false
      }
    }
  })json");

  EXPECT_EQ(hours.market_date, "2026-12-25");
  EXPECT_FALSE(hours.is_open());
  EXPECT_FALSE(hours.market_opened_at.has_value());
  EXPECT_FALSE(hours.market_closed_at.has_value());
  EXPECT_FALSE(hours.pre_market_opened_at.has_value());
  EXPECT_FALSE(hours.after_hours_closed_at.has_value());
}

TEST_F(SchwabMarketHoursTest, AllowsMissingOrEmptyOptionalPreAndPostMarket) {
  const market_hours hours_missing = fetch_hours("2026-03-16", R"json({
    "equity": {
      "EQ": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-03-16T13:30:00Z",
              "end": "2026-03-16T20:00:00Z"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_TRUE(hours_missing.is_open());
  EXPECT_TRUE(hours_missing.market_opened_at.has_value());
  EXPECT_TRUE(hours_missing.market_closed_at.has_value());
  EXPECT_FALSE(hours_missing.pre_market_opened_at.has_value());
  EXPECT_FALSE(hours_missing.after_hours_closed_at.has_value());

  const market_hours hours_empty = fetch_hours("2026-03-16", R"json({
    "equity": {
      "EQ": {
        "isOpen": true,
        "sessionHours": {
          "preMarket": [],
          "regularMarket": [
            {
              "start": "2026-03-16T13:30:00Z",
              "end": "2026-03-16T20:00:00Z"
            }
          ],
          "postMarket": null
        }
      }
    }
  })json");
  EXPECT_TRUE(hours_empty.is_open());
  EXPECT_FALSE(hours_empty.pre_market_opened_at.has_value());
  EXPECT_FALSE(hours_empty.after_hours_closed_at.has_value());
}

TEST_F(SchwabMarketHoursTest, ThrowsOnHttpError) {
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({"errors": ["service unavailable"]})json",
          beast::http::status::internal_server_error),
      std::runtime_error);
}

TEST_F(SchwabMarketHoursTest, RejectsInvalidAndMalformedJson) {
  EXPECT_THROW((void)_api->get_equity_market_hours(""), std::invalid_argument);

  EXPECT_THROW((void)fetch_hours("2026-03-16", "[]"), std::runtime_error);
  EXPECT_THROW((void)fetch_hours("2026-03-16", "{}"), std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours("2026-03-16", R"({"equity": {}})"), std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16", R"({"equity": {"EQ": {"isOpen": "true"}}})"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16", R"({"equity": {"EQ": {"isOpen": true}}})"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {"regularMarket": []}
              }
            }
          })json"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {
                  "regularMarket": [{"start": "2026-03-16T13:30:00Z"}]
                }
              }
            }
          })json"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {
                  "regularMarket": [
                    {"start": "not-a-timestamp", "end": "2026-03-16T20:00:00Z"}
                  ]
                }
              }
            }
          })json"),
      std::invalid_argument);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {
                  "preMarket": "invalid",
                  "regularMarket": [
                    {
                      "start": "2026-03-16T13:30:00Z",
                      "end": "2026-03-16T20:00:00Z"
                    }
                  ]
                }
              }
            }
          })json"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {
                  "regularMarket": [
                    {
                      "start": "2026-03-16T13:30:00Z",
                      "end": "2026-03-16T20:00:00Z"
                    }
                  ],
                  "postMarket": [{"start": "2026-03-16T20:00:00Z"}]
                }
              }
            }
          })json"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours("2026-03-16", R"({"equity": null})"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours("2026-03-16", R"({"equity": {"EQ": null}})"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"({"equity": {"EQ": {"isOpen": true, "sessionHours": null}}})"),
      std::runtime_error);
  EXPECT_THROW(
      (void)fetch_hours(
          "2026-03-16",
          R"json({
            "equity": {
              "EQ": {
                "isOpen": true,
                "sessionHours": {"regularMarket": null}
              }
            }
          })json"),
      std::runtime_error);
}

TEST_F(
    SchwabMarketHoursTest, ParsesClosedWithNullSessionHoursAndDstBoundaries) {
  const market_hours closed_null_sessions = fetch_hours("2026-03-08", R"json({
    "equity": {
      "EQ": {
        "date": "2026-03-08",
        "isOpen": false,
        "sessionHours": null
      }
    }
  })json");
  EXPECT_FALSE(closed_null_sessions.is_open());
  EXPECT_FALSE(closed_null_sessions.market_opened_at.has_value());
  EXPECT_FALSE(closed_null_sessions.market_closed_at.has_value());

  // Friday before spring-forward (2026-03-06, EST -05:00).
  const market_hours pre_spring = fetch_hours("2026-03-06", R"json({
    "equity": {
      "EQ": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-03-06T09:30:00-05:00",
              "end": "2026-03-06T16:00:00-05:00"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_EQ(
      *pre_spring.market_opened_at, parse_iso8601("2026-03-06T14:30:00Z"));
  EXPECT_EQ(
      *pre_spring.market_closed_at, parse_iso8601("2026-03-06T21:00:00Z"));

  // Monday after spring-forward (2026-03-09, EDT -04:00).
  const market_hours post_spring = fetch_hours("2026-03-09", R"json({
    "equity": {
      "EQ": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-03-09T09:30:00-04:00",
              "end": "2026-03-09T16:00:00-04:00"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_EQ(
      *post_spring.market_opened_at, parse_iso8601("2026-03-09T13:30:00Z"));
  EXPECT_EQ(
      *post_spring.market_closed_at, parse_iso8601("2026-03-09T20:00:00Z"));

  // Monday after fall-back (2026-11-02, EST -05:00).
  const market_hours post_fall = fetch_hours("2026-11-02", R"json({
    "equity": {
      "EQ": {
        "isOpen": true,
        "sessionHours": {
          "regularMarket": [
            {
              "start": "2026-11-02T09:30:00-05:00",
              "end": "2026-11-02T16:00:00-05:00"
            }
          ]
        }
      }
    }
  })json");
  EXPECT_EQ(*post_fall.market_opened_at, parse_iso8601("2026-11-02T14:30:00Z"));
  EXPECT_EQ(*post_fall.market_closed_at, parse_iso8601("2026-11-02T21:00:00Z"));
}

} // namespace
} // namespace howling::schwab
