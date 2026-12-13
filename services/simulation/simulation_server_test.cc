#include "services/simulation/simulation_server.h"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <future>
#include <generator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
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
#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "google/protobuf/timestamp.pb.h"
#include "net/test_tls_cert.h"
#include "services/database.h"
#include "services/mock_database.h"
#include "services/mock_security.h"
#include "services/security/certificate_bundle.h"
#include "signaling/cancellation.h"
#include "signaling/signal_handler.h"
#include "strings/json.h"
#include "time/conversion.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::testing::_;
using ::testing::HasSubstr;
using ::testing::NiceMock;
using ::testing::Return;

constexpr seconds TEST_TIMEOUT{5};
constexpr milliseconds FAST_POLL_INTERVAL{10};

struct cancel_on_exit {
  cancellation& cancel;
  ~cancel_on_exit() { cancel.cancel(); }
};

class http_test_client {
public:
  explicit http_test_client(std::uint16_t port) : _stream(_io_context) {
    asio::ip::tcp::resolver resolver(_io_context);
    auto endpoints = resolver.resolve("127.0.0.1", std::to_string(port));
    _stream.connect(endpoints);
  }

  ~http_test_client() {
    beast::error_code ignore_error;
    _stream.socket().shutdown(
        asio::ip::tcp::socket::shutdown_both, ignore_error);
  }

  http::response<http::string_body>
  send(http::request<http::string_body> request) {
    request.set(http::field::host, "127.0.0.1");
    request.keep_alive(true);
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

std::chrono::system_clock::time_point
make_utc(int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  return date + std::chrono::hours{hour} + std::chrono::minutes{minute} +
      std::chrono::seconds{second};
}

std::generator<std::variant<Candle, Market>> make_deterministic_replay() {
  const std::chrono::system_clock::time_point base_time =
      make_utc(2026, 3, 16, 14, 0, 0);

  Market market;
  market.set_symbol(stock::NVDA);
  market.set_bid(99.0);
  market.set_bid_lots(100);
  market.set_ask(100.0);
  market.set_ask_lots(100);
  market.set_last(99.5);
  market.set_last_lots(100);
  *market.mutable_emitted_at() = to_proto(base_time);
  co_yield market;

  const std::vector<double> closes{100.0, 95.0, 90.0};
  for (std::size_t i = 0; i < closes.size(); ++i) {
    Candle candle;
    candle.set_open(closes[i]);
    candle.set_close(closes[i]);
    candle.set_high(closes[i] + 0.5);
    candle.set_low(closes[i] - 0.5);
    candle.set_volume(1000);
    *candle.mutable_opened_at() = to_proto(base_time + std::chrono::minutes{i});
    *candle.mutable_duration() = to_proto(std::chrono::seconds{60});
    co_yield candle;
  }
}

class SimulationServerTest : public ::testing::Test {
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

  database_pool _db_pool{[]() -> std::unique_ptr<database> {
    return std::make_unique<NiceMock<mock_database>>();
  }};
  NiceMock<mock_security_client> _security;
};

TEST_F(SimulationServerTest, ExitsCleanlyOnSigterm) {
  std::promise<int> ready_promise;
  std::future<int> ready_future = ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_simulation_server(
        _db_pool,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port) {
           ready_promise.set_value(grpc_port);
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_GT(ready_future.get(), 0);

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

TEST_F(SimulationServerTest, ExitsCleanlyOnSigint) {
  std::promise<int> ready_promise;
  std::future<int> ready_future = ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_simulation_server(
        _db_pool,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port) {
           ready_promise.set_value(grpc_port);
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_GT(ready_future.get(), 0);

  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGINT);
}

TEST_F(SimulationServerTest, RejectsInvalidOptions) {
  const cancellation cancel;
  EXPECT_THROW(
      run_simulation_server(_db_pool, _security, cancel, {.grpc_address = ""}),
      std::invalid_argument);
  EXPECT_THROW(
      run_simulation_server(
          _db_pool, _security, cancel, {.mcp_bind_address = ""}),
      std::invalid_argument);
  EXPECT_THROW(
      run_simulation_server(
          _db_pool, _security, cancel, {.mcp_worker_threads = 0}),
      std::invalid_argument);
}

TEST_F(
    SimulationServerTest,
    McpEndpointServesSimulateOverInProcessGrpcAndExitsCleanly) {
  database_pool replay_db_pool{[]() -> std::unique_ptr<database> {
    std::unique_ptr<NiceMock<mock_database>> mock =
        std::make_unique<NiceMock<mock_database>>();
    ON_CALL(*mock, replay(_, _, _)).WillByDefault([]() {
      return make_deterministic_replay();
    });
    return mock;
  }};

  std::promise<int> grpc_ready_promise;
  std::future<int> grpc_ready_future = grpc_ready_promise.get_future();
  std::promise<std::uint16_t> mcp_ready_promise;
  std::future<std::uint16_t> mcp_ready_future = mcp_ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_simulation_server(
        replay_db_pool,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .mcp_bind_address = "127.0.0.1",
         .mcp_port = 0,
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready =
             [&](int grpc_port) { grpc_ready_promise.set_value(grpc_port); },
         .on_mcp_ready =
             [&](std::uint16_t mcp_port) {
               mcp_ready_promise.set_value(mcp_port);
             }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(
      grpc_ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_GT(grpc_ready_future.get(), 0);
  ASSERT_EQ(mcp_ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  const std::uint16_t mcp_port = mcp_ready_future.get();
  ASSERT_GT(mcp_port, 0);

  // Use an unauthenticated keep-alive client without an Origin header.
  http_test_client client(mcp_port);

  // 1. GET /status -> 200 OK, tool_count == 1, resource_count == 0.
  {
    const http::response<http::string_body> response = client.send(
        http::request<http::string_body>{http::verb::get, "/status", 11});
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value body = to_json(response.body());
    EXPECT_EQ(body["status"].asString(), "ok");
    EXPECT_EQ(body["server_name"].asString(), "howling-simulation-mcp");
    EXPECT_EQ(body["tool_count"].asUInt64(), 1U);
    EXPECT_EQ(body["resource_count"].asUInt64(), 0U);
  }

  // 2. POST /mcp tools/list -> sole tool "simulate".
  {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() =
        R"json({"jsonrpc":"2.0","id":1,"method":"tools/list"})json";
    const http::response<http::string_body> response = client.send(request);
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value body = to_json(response.body());
    const Json::Value& tools = body["result"]["tools"];
    ASSERT_EQ(tools.size(), 1U);
    EXPECT_EQ(tools[0]["name"].asString(), "simulate");
  }

  // 3. POST /mcp tools/call "simulate" -> end-to-end in-process gRPC call.
  {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = R"json({
      "jsonrpc": "2.0",
      "id": 2,
      "method": "tools/call",
      "params": {
        "name": "simulate",
        "arguments": {
          "symbol": "NVDA",
          "analyzer": {
            "rsi": {
              "period": 2,
              "oversoldThreshold": 30.0,
              "overboughtThreshold": 70.0,
              "candlePeriod": "ONE"
            }
          },
          "startAt": "2026-03-16T14:00:00Z",
          "endAt": "2026-03-16T14:05:00Z",
          "initialBalance": 10000.0
        }
      }
    })json";
    const http::response<http::string_body> response = client.send(request);
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_FALSE(rpc_body["result"]["isError"].asBool());
    ASSERT_EQ(rpc_body["result"]["content"].size(), 1U);

    const Json::Value sim_response =
        to_json(rpc_body["result"]["content"][0]["text"].asString());
    ASSERT_TRUE(sim_response["trades"].isArray());
    ASSERT_EQ(sim_response["trades"].size(), 1U);
    EXPECT_EQ(sim_response["trades"][0]["symbol"].asString(), "NVDA");
    EXPECT_EQ(sim_response["trades"][0]["action"].asString(), "BUY");
    EXPECT_DOUBLE_EQ(sim_response["trades"][0]["price"].asDouble(), 100.0);
    EXPECT_EQ(sim_response["trades"][0]["quantity"].asString(), "10");
    EXPECT_TRUE(sim_response["trades"][0]["dryRun"].asBool());
    EXPECT_EQ(
        sim_response["trades"][0]["executedAt"].asString(),
        "2026-03-16T14:03:00Z");
    EXPECT_DOUBLE_EQ(sim_response["finalBalance"].asDouble(), 9000.0);
  }

  // 4a. POST /mcp tools/call unknown tool -> JSON-RPC -32602.
  {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = R"json({
      "jsonrpc": "2.0",
      "id": 3,
      "method": "tools/call",
      "params": {"name": "unknown_tool", "arguments": {}}
    })json";
    const http::response<http::string_body> response = client.send(request);
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value body = to_json(response.body());
    EXPECT_EQ(body["error"]["code"].asInt(), -32602);
  }

  // 4b. POST /mcp tools/call invalid ProtoJSON -> isError: true.
  {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = R"json({
      "jsonrpc": "2.0",
      "id": 4,
      "method": "tools/call",
      "params": {
        "name": "simulate",
        "arguments": {
          "symbol": "nvda",
          "analyzer": {"howling": {}},
          "startAt": "2026-03-16T14:00:00Z",
          "endAt": "2026-03-16T14:05:00Z",
          "initialBalance": 10000.0
        }
      }
    })json";
    const http::response<http::string_body> response = client.send(request);
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value body = to_json(response.body());
    EXPECT_TRUE(body["result"]["isError"].asBool());
  }

  // 4c. POST /mcp tools/call validate_request failures -> isError: true with
  // INVALID_ARGUMENT (negative/non-finite balance and unsupported zigZag).
  {
    const std::vector<Json::Value> invalid_requests = []() {
      std::vector<Json::Value> cases;
      const auto make_args = []() {
        Json::Value args(Json::objectValue);
        args["symbol"] = "NVDA";
        args["analyzer"]["howling"] = Json::Value(Json::objectValue);
        args["startAt"] = "2026-03-16T14:00:00Z";
        args["endAt"] = "2026-03-16T14:05:00Z";
        args["initialBalance"] = 10000.0;
        return args;
      };

      Json::Value negative_balance = make_args();
      negative_balance["initialBalance"] = -1.0;
      cases.push_back(negative_balance);

      Json::Value nan_balance = make_args();
      nan_balance["initialBalance"] = "NaN";
      cases.push_back(nan_balance);

      Json::Value inf_balance = make_args();
      inf_balance["initialBalance"] = "Infinity";
      cases.push_back(inf_balance);

      Json::Value zig_zag = make_args();
      zig_zag["analyzer"].clear();
      zig_zag["analyzer"]["zigZag"]["threshold"] = 0.05;
      cases.push_back(zig_zag);
      return cases;
    }();

    for (std::size_t i = 0; i < invalid_requests.size(); ++i) {
      Json::Value rpc_request(Json::objectValue);
      rpc_request["jsonrpc"] = "2.0";
      rpc_request["id"] = static_cast<int>(5 + i);
      rpc_request["method"] = "tools/call";
      rpc_request["params"]["name"] = "simulate";
      rpc_request["params"]["arguments"] = invalid_requests[i];

      http::request<http::string_body> request{http::verb::post, "/mcp", 11};
      request.set(http::field::content_type, "application/json");
      request.body() = to_string(rpc_request);

      const http::response<http::string_body> response = client.send(request);
      ASSERT_EQ(response.result(), http::status::ok) << "case " << i;
      const Json::Value body = to_json(response.body());
      EXPECT_TRUE(body["result"]["isError"].asBool()) << "case " << i;
      EXPECT_THAT(
          body["result"]["content"][0]["text"].asString(),
          HasSubstr("INVALID_ARGUMENT"))
          << "case " << i;
    }
  }

  // 4d. Subsequent valid simulate call on the same server still succeeds.
  {
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = R"json({
      "jsonrpc": "2.0",
      "id": 9,
      "method": "tools/call",
      "params": {
        "name": "simulate",
        "arguments": {
          "symbol": "NVDA",
          "analyzer": {"noop": {}},
          "startAt": "2026-03-16T14:00:00Z",
          "endAt": "2026-03-16T14:05:00Z",
          "initialBalance": 10000.0
        }
      }
    })json";
    const http::response<http::string_body> response = client.send(request);
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_FALSE(rpc_body["result"]["isError"].asBool());
    const Json::Value sim_response =
        to_json(rpc_body["result"]["content"][0]["text"].asString());
    EXPECT_DOUBLE_EQ(sim_response["finalBalance"].asDouble(), 10000.0);
  }

  // 5. Trigger SIGTERM while the keep-alive connection remains open.
  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

} // namespace
} // namespace howling
