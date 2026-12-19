#include "services/simulation/simulation_server.h"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <format>
#include <future>
#include <generator>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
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

Json::Value make_signal_reference_json(std::string_view name) {
  Json::Value ref(Json::objectValue);
  ref["logical"]["signalReference"]["name"] = std::string(name);
  return ref;
}

Json::Value make_simulate_arguments(const Json::Value& analyzer_json) {
  Json::Value args(Json::objectValue);
  args["symbol"] = "NVDA";
  args["analyzer"] = analyzer_json;
  args["startAt"] = "2026-03-16T14:00:00Z";
  args["endAt"] = "2026-03-16T14:05:00Z";
  args["initialBalance"] = 10000.0;
  return args;
}

Json::Value make_recursive_composite_analyzer_json() {
  Json::Value rsi(Json::objectValue);
  rsi["rsi"]["period"] = 2;
  rsi["rsi"]["oversoldThreshold"] = 30.0;
  rsi["rsi"]["overboughtThreshold"] = 70.0;
  rsi["rsi"]["candlePeriod"] = "ONE";

  Json::Value hours(Json::objectValue);
  hours["marketHours"] = Json::Value(Json::objectValue);

  Json::Value buy_actions(Json::arrayValue);
  buy_actions.append("BUY");

  Json::Value filter_actions(Json::arrayValue);
  filter_actions.append("BUY");
  filter_actions.append("SELL");

  Json::Value decision_match(Json::objectValue);
  decision_match["decision"]["source"] = make_signal_reference_json("rsi_fast");
  decision_match["decision"]["actions"] = buy_actions;
  decision_match["decision"]["minimumConfidence"] = 0.5;

  Json::Value market_open(Json::objectValue);
  market_open["state"] = "MARKET_OPEN";

  Json::Value conditions(Json::arrayValue);
  conditions.append(market_open);
  conditions.append(decision_match);

  Json::Value vote_entries(Json::arrayValue);
  Json::Value rsi_entry(Json::objectValue);
  rsi_entry["analyzer"] = make_signal_reference_json("rsi_fast");
  rsi_entry["weight"] = 2.0;
  vote_entries.append(rsi_entry);
  Json::Value noop_entry(Json::objectValue);
  noop_entry["analyzer"]["noop"] = Json::Value(Json::objectValue);
  noop_entry["weight"] = 1.0;
  vote_entries.append(noop_entry);

  Json::Value weighted_vote(Json::objectValue);
  weighted_vote["logical"]["weightedVote"]["entries"] = vote_entries;
  weighted_vote["logical"]["weightedVote"]["buyThreshold"] = 0.5;
  weighted_vote["logical"]["weightedVote"]["sellThreshold"] = 0.5;

  Json::Value filter(Json::objectValue);
  filter["logical"]["filter"]["allowActions"] = filter_actions;
  filter["logical"]["filter"]["child"] = weighted_vote;

  Json::Value conditional(Json::objectValue);
  conditional["logical"]["conditional"]["condition"]["allOf"]["conditions"] =
      conditions;
  conditional["logical"]["conditional"]["thenAnalyzer"] = filter;
  conditional["logical"]["conditional"]["elseAnalyzer"]["noop"] =
      Json::Value(Json::objectValue);

  Json::Value gate(Json::objectValue);
  gate["logical"]["gate"]["gate"] = make_signal_reference_json("hours");
  gate["logical"]["gate"]["gatedActions"] = buy_actions;
  gate["logical"]["gate"]["taperMode"] = "MULTIPLICATIVE";
  gate["logical"]["gate"]["target"] = conditional;

  Json::Value root(Json::objectValue);
  root["logical"]["scope"]["signals"]["rsi_fast"] = rsi;
  root["logical"]["scope"]["signals"]["hours"] = hours;
  root["logical"]["scope"]["body"] = gate;
  return root;
}

TEST_F(
    SimulationServerTest,
    McpEndpointExecutesAndValidatesRecursiveCompositeAnalyzers) {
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

  http_test_client client(mcp_port);

  // 1. Discover recursive $defs / logical schema via tools/list.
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
    const Json::Value& input_schema = tools[0]["inputSchema"];
    EXPECT_EQ(
        input_schema["properties"]["analyzer"]["$ref"].asString(),
        "#/$defs/howling.Analyzer");

    const Json::Value& defs = input_schema["$defs"];
    ASSERT_TRUE(defs.isMember("howling.Analyzer"));
    ASSERT_TRUE(defs.isMember("howling.Analyzer.Logical.Condition"));
    const Json::Value& logical_props =
        defs["howling.Analyzer"]["properties"]["logical"]["properties"];
    std::set<std::string> logical_kinds;
    for (const std::string& key : logical_props.getMemberNames()) {
      logical_kinds.insert(key);
    }
    EXPECT_EQ(
        logical_kinds,
        (std::set<std::string>{
            "conditional",
            "consensus",
            "filter",
            "gate",
            "priority",
            "scope",
            "signalReference",
            "weightedVote",
            "window"}));
    EXPECT_EQ(
        logical_props["filter"]["properties"]["child"]["$ref"].asString(),
        "#/$defs/howling.Analyzer");
    EXPECT_EQ(
        logical_props["conditional"]["properties"]["condition"]["$ref"]
            .asString(),
        "#/$defs/howling.Analyzer.Logical.Condition");
  }

  // 2. Execute recursive composite Analyzer over deterministic replay.
  {
    Json::Value rpc_request(Json::objectValue);
    rpc_request["jsonrpc"] = "2.0";
    rpc_request["id"] = 2;
    rpc_request["method"] = "tools/call";
    rpc_request["params"]["name"] = "simulate";
    rpc_request["params"]["arguments"] =
        make_simulate_arguments(make_recursive_composite_analyzer_json());

    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = to_string(rpc_request);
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
    EXPECT_EQ(
        sim_response["trades"][0]["executedAt"].asString(),
        "2026-03-16T14:03:00Z");
    EXPECT_DOUBLE_EQ(sim_response["finalBalance"].asDouble(), 9000.0);
  }

  // 3. Reject invalid recursive trees with deterministic INVALID_ARGUMENT.
  {
    std::vector<Json::Value> invalid_analyzers;

    // Nested zigZag inside logical filter.
    {
      Json::Value nested_zig_zag(Json::objectValue);
      nested_zig_zag["logical"]["filter"]["child"]["zigZag"]["threshold"] =
          0.05;
      invalid_analyzers.push_back(nested_zig_zag);
    }

    // Depth > 64: root Analyzer (depth 1) -> Conditional.condition (depth 2) ->
    // 63 nested `not` wrappers (depth 65 > 64), staying within ProtoJSON's
    // JSON nesting limit so SimulationService returns INVALID_ARGUMENT.
    {
      Json::Value condition(Json::objectValue);
      condition["state"] = "MARKET_OPEN";
      for (int i = 0; i < 63; ++i) {
        Json::Value wrapper(Json::objectValue);
        wrapper["not"] = condition;
        condition = wrapper;
      }
      Json::Value deep_tree(Json::objectValue);
      deep_tree["logical"]["conditional"]["condition"] = condition;
      deep_tree["logical"]["conditional"]["thenAnalyzer"]["noop"] =
          Json::Value(Json::objectValue);
      invalid_analyzers.push_back(deep_tree);
    }

    // Unresolved SignalReference inside Scope.
    {
      Json::Value unresolved(Json::objectValue);
      unresolved["logical"]["scope"]["signals"]["present"]["noop"] =
          Json::Value(Json::objectValue);
      unresolved["logical"]["scope"]["body"] =
          make_signal_reference_json("missing");
      invalid_analyzers.push_back(unresolved);
    }

    // Cyclic SignalReference inside Scope.
    {
      Json::Value cyclic(Json::objectValue);
      cyclic["logical"]["scope"]["signals"]["a"] =
          make_signal_reference_json("b");
      cyclic["logical"]["scope"]["signals"]["b"] =
          make_signal_reference_json("a");
      cyclic["logical"]["scope"]["body"] = make_signal_reference_json("a");
      invalid_analyzers.push_back(cyclic);
    }

    // Window.size > 10000.
    {
      Json::Value oversized_window(Json::objectValue);
      oversized_window["logical"]["window"]["child"]["noop"] =
          Json::Value(Json::objectValue);
      oversized_window["logical"]["window"]["size"] = 10001;
      invalid_analyzers.push_back(oversized_window);
    }

    // NaN WeightedVote weight.
    {
      Json::Value nan_weight(Json::objectValue);
      Json::Value entry(Json::objectValue);
      entry["analyzer"]["noop"] = Json::Value(Json::objectValue);
      entry["weight"] = "NaN";
      nan_weight["logical"]["weightedVote"]["entries"].append(entry);
      invalid_analyzers.push_back(nan_weight);
    }

    // Zero WeightedVote weight.
    {
      Json::Value zero_weight(Json::objectValue);
      Json::Value entry(Json::objectValue);
      entry["analyzer"]["noop"] = Json::Value(Json::objectValue);
      entry["weight"] = 0.0;
      zero_weight["logical"]["weightedVote"]["entries"].append(entry);
      invalid_analyzers.push_back(zero_weight);
    }

    // Negative WeightedVote weight.
    {
      Json::Value negative_weight(Json::objectValue);
      Json::Value entry(Json::objectValue);
      entry["analyzer"]["noop"] = Json::Value(Json::objectValue);
      entry["weight"] = -1.5;
      negative_weight["logical"]["weightedVote"]["entries"].append(entry);
      invalid_analyzers.push_back(negative_weight);
    }

    for (std::size_t i = 0; i < invalid_analyzers.size(); ++i) {
      Json::Value rpc_request(Json::objectValue);
      rpc_request["jsonrpc"] = "2.0";
      rpc_request["id"] = static_cast<int>(10 + i);
      rpc_request["method"] = "tools/call";
      rpc_request["params"]["name"] = "simulate";
      rpc_request["params"]["arguments"] =
          make_simulate_arguments(invalid_analyzers[i]);

      http::request<http::string_body> request{http::verb::post, "/mcp", 11};
      request.set(http::field::content_type, "application/json");
      request.body() = to_string(rpc_request);
      const http::response<http::string_body> response = client.send(request);
      ASSERT_EQ(response.result(), http::status::ok) << "case " << i;

      const Json::Value rpc_body = to_json(response.body());
      EXPECT_TRUE(rpc_body["result"]["isError"].asBool()) << "case " << i;
      EXPECT_THAT(
          rpc_body["result"]["content"][0]["text"].asString(),
          HasSubstr("INVALID_ARGUMENT"))
          << "case " << i;
    }
  }

  // 4. Clean shutdown on SIGTERM.
  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

TEST_F(SimulationServerTest, McpEndpointHandlesProtoJsonEdgeCasesAndDeepTrees) {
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

  http_test_client client(mcp_port);
  int next_id = 100;

  auto call_raw_analyzer_json = [&](std::string_view analyzer_json_str) {
    ++next_id;
    const std::string body = std::format(
        R"json({{
          "jsonrpc": "2.0",
          "id": {},
          "method": "tools/call",
          "params": {{
            "name": "simulate",
            "arguments": {{
              "symbol": "NVDA",
              "analyzer": {},
              "startAt": "2026-03-16T14:00:00Z",
              "endAt": "2026-03-16T14:05:00Z",
              "initialBalance": 10000.0
            }}
          }}
        }})json",
        next_id,
        analyzer_json_str);
    http::request<http::string_body> request{http::verb::post, "/mcp", 11};
    request.set(http::field::content_type, "application/json");
    request.body() = body;
    return client.send(request);
  };

  // 1. "NaN", "Infinity", "-Infinity" across double/float fields via JSON.
  const std::vector<std::string> non_finite_cases = {
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": "NaN"}]
          }
        }
      })json",
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": "Infinity"}]
          }
        }
      })json",
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": "-Infinity"}]
          }
        }
      })json",
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": 1.0}],
            "buyThreshold": "NaN"
          }
        }
      })json",
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": 1.0}],
            "sellThreshold": "-Infinity"
          }
        }
      })json",
      R"json({
        "logical": {
          "filter": {"child": {"noop": {}}, "minimumConfidence": "NaN"}
        }
      })json",
      R"json({
        "logical": {
          "filter": {"child": {"noop": {}}, "confidenceScale": "Infinity"}
        }
      })json",
      R"json({
        "logical": {
          "gate": {
            "gate": {"noop": {}},
            "target": {"noop": {}},
            "blockThreshold": "-Infinity"
          }
        }
      })json",
      R"json({
        "logical": {
          "conditional": {
            "condition": {
              "decision": {
                "source": {"noop": {}},
                "minimumConfidence": "NaN"
              }
            },
            "thenAnalyzer": {"noop": {}}
          }
        }
      })json",
      R"json({"marketHours":{"openHour":"NaN"}})json",
      R"json({"marketHours":{"closeHour":"Infinity"}})json",
      R"json({"marketHours":{"taperStartHour":"-Infinity"}})json",
      R"json({"profit":{"minimumProfit":"NaN"}})json",
      R"json({"profit":{"confidenceScaler":"Infinity"}})json",
      R"json({"bollinger":{"confidenceScaler":"-Infinity"}})json",
  };
  for (std::size_t i = 0; i < non_finite_cases.size(); ++i) {
    const http::response<http::string_body> response =
        call_raw_analyzer_json(non_finite_cases[i]);
    ASSERT_EQ(response.result(), http::status::ok) << "non-finite case " << i;
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_TRUE(rpc_body["result"]["isError"].asBool())
        << "non-finite case " << i << ": " << response.body();
    EXPECT_THAT(
        rpc_body["result"]["content"][0]["text"].asString(),
        HasSubstr("INVALID_ARGUMENT"))
        << "non-finite case " << i;
  }

  // 2. Negative zero (-0.0) in JSON: rejected for weights/scales/minimumProfit,
  // accepted for MarketHours.
  const std::vector<std::string> negative_zero_invalid = {
      R"json({
        "logical": {
          "weightedVote": {
            "entries": [{"analyzer": {"noop": {}}, "weight": -0.0}]
          }
        }
      })json",
      R"json({
        "logical": {
          "filter": {"child": {"noop": {}}, "confidenceScale": -0.0}
        }
      })json",
      R"json({"profit":{"minimumProfit":-0.0}})json",
  };
  for (std::size_t i = 0; i < negative_zero_invalid.size(); ++i) {
    const http::response<http::string_body> response =
        call_raw_analyzer_json(negative_zero_invalid[i]);
    ASSERT_EQ(response.result(), http::status::ok) << "neg-zero case " << i;
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_TRUE(rpc_body["result"]["isError"].asBool())
        << "neg-zero case " << i;
    EXPECT_THAT(
        rpc_body["result"]["content"][0]["text"].asString(),
        HasSubstr("INVALID_ARGUMENT"))
        << "neg-zero case " << i;
  }

  {
    const http::response<http::string_body> response = call_raw_analyzer_json(
        R"json({
          "marketHours": {
            "openHour": -0.0,
            "closeHour": 15.5,
            "taperStartHour": -0.0,
            "buyCutoffHour": 15.0
          }
        })json");
    ASSERT_EQ(response.result(), http::status::ok);
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_FALSE(rpc_body["result"]["isError"].asBool()) << response.body();
  }

  // 3. Empty {} submessages and Scope with empty key "".
  const std::vector<std::string> empty_submessage_cases = {
      R"json({})json",
      R"json({"logical":{}})json",
      R"json({
        "logical": {
          "conditional": {
            "condition": {"state": "MARKET_OPEN"},
            "thenAnalyzer": {"noop": {}},
            "elseAnalyzer": {}
          }
        }
      })json",
      R"json({
        "logical": {
          "conditional": {
            "condition": {},
            "thenAnalyzer": {"noop": {}}
          }
        }
      })json",
      R"json({
        "logical": {"gate": {"gate": {}, "target": {"noop": {}}}}
      })json",
      R"json({
        "logical": {
          "scope": {"signals": {"": {"noop": {}}}, "body": {"noop": {}}}
        }
      })json",
      R"json({
        "logical": {
          "scope": {"signals": {"a": {}}, "body": {"noop": {}}}
        }
      })json",
      R"json({"logical":{"scope":{"signals":{},"body":{"noop":{}}}}})json",
      R"json({"logical":{"weightedVote":{"entries":[{}]}}})json",
  };
  for (std::size_t i = 0; i < empty_submessage_cases.size(); ++i) {
    const http::response<http::string_body> response =
        call_raw_analyzer_json(empty_submessage_cases[i]);
    ASSERT_EQ(response.result(), http::status::ok) << "empty case " << i;
    const Json::Value rpc_body = to_json(response.body());
    EXPECT_TRUE(rpc_body["result"]["isError"].asBool())
        << "empty case " << i << ": " << response.body();
    EXPECT_THAT(
        rpc_body["result"]["content"][0]["text"].asString(),
        HasSubstr("INVALID_ARGUMENT"))
        << "empty case " << i;
  }

  // 4. Exact depth = 64 via Conditional + 62 Not wrappers (succeeds) and
  // exact 256 nodes (succeeds) vs 257 nodes (INVALID_ARGUMENT).
  {
    Json::Value condition64(Json::objectValue);
    condition64["state"] = "MARKET_OPEN";
    for (int i = 0; i < 62; ++i) {
      Json::Value wrapper(Json::objectValue);
      wrapper["not"] = condition64;
      condition64 = wrapper;
    }
    Json::Value tree64(Json::objectValue);
    tree64["logical"]["conditional"]["condition"] = condition64;
    tree64["logical"]["conditional"]["thenAnalyzer"]["noop"] =
        Json::Value(Json::objectValue);
    const http::response<http::string_body> response64 =
        call_raw_analyzer_json(to_string(tree64));
    ASSERT_EQ(response64.result(), http::status::ok);
    const Json::Value rpc64 = to_json(response64.body());
    EXPECT_FALSE(rpc64["result"]["isError"].asBool()) << response64.body();
  }

  {
    Json::Value priority256(Json::objectValue);
    Json::Value children(Json::arrayValue);
    for (int i = 0; i < 255; ++i) {
      Json::Value child(Json::objectValue);
      child["noop"] = Json::Value(Json::objectValue);
      children.append(child);
    }
    priority256["logical"]["priority"]["children"] = children;
    const http::response<http::string_body> response256 =
        call_raw_analyzer_json(to_string(priority256));
    ASSERT_EQ(response256.result(), http::status::ok);
    EXPECT_FALSE(to_json(response256.body())["result"]["isError"].asBool())
        << response256.body();

    Json::Value extra(Json::objectValue);
    extra["noop"] = Json::Value(Json::objectValue);
    priority256["logical"]["priority"]["children"].append(extra);
    const http::response<http::string_body> response257 =
        call_raw_analyzer_json(to_string(priority256));
    ASSERT_EQ(response257.result(), http::status::ok);
    const Json::Value rpc257 = to_json(response257.body());
    EXPECT_TRUE(rpc257["result"]["isError"].asBool());
    EXPECT_THAT(
        rpc257["result"]["content"][0]["text"].asString(),
        HasSubstr("INVALID_ARGUMENT"));
  }

  // 5. Deeply nested Filter JSON: depth 30 vs depth 35 (ProtoJSON recursion
  // limit -> clean MCP error).
  {
    auto make_filter_chain_json = [](int depth) {
      Json::Value current(Json::objectValue);
      current["noop"] = Json::Value(Json::objectValue);
      for (int i = 1; i < depth; ++i) {
        Json::Value wrapper(Json::objectValue);
        wrapper["logical"]["filter"]["child"] = current;
        current = wrapper;
      }
      return current;
    };

    const http::response<http::string_body> response30 =
        call_raw_analyzer_json(to_string(make_filter_chain_json(30)));
    ASSERT_EQ(response30.result(), http::status::ok);
    EXPECT_FALSE(to_json(response30.body())["result"]["isError"].asBool())
        << response30.body();

    const http::response<http::string_body> response35 =
        call_raw_analyzer_json(to_string(make_filter_chain_json(35)));
    ASSERT_EQ(response35.result(), http::status::ok);
    const Json::Value rpc35 = to_json(response35.body());
    EXPECT_TRUE(rpc35["result"]["isError"].asBool()) << response35.body();
    EXPECT_THAT(
        rpc35["result"]["content"][0]["text"].asString(),
        HasSubstr("Invalid SimulateRequest ProtoJSON"));
  }

  // 6. WeightedVote weight overflow via JSON (1e308 + 1e308) ->
  // INVALID_ARGUMENT.
  {
    const http::response<http::string_body> response_overflow =
        call_raw_analyzer_json(
            R"json({
              "logical": {
                "weightedVote": {
                  "entries": [
                    {"analyzer": {"noop": {}}, "weight": 1e308},
                    {"analyzer": {"noop": {}}, "weight": 1e308}
                  ]
                }
              }
            })json");
    ASSERT_EQ(response_overflow.result(), http::status::ok);
    const Json::Value rpc_overflow = to_json(response_overflow.body());
    EXPECT_TRUE(rpc_overflow["result"]["isError"].asBool())
        << response_overflow.body();
    EXPECT_THAT(
        rpc_overflow["result"]["content"][0]["text"].asString(),
        HasSubstr("INVALID_ARGUMENT"));
  }

  // Server still responds cleanly after pathological request.
  {
    const http::response<http::string_body> ok_response =
        call_raw_analyzer_json(R"json({"noop":{}})json");
    ASSERT_EQ(ok_response.result(), http::status::ok);
    EXPECT_FALSE(to_json(ok_response.body())["result"]["isError"].asBool());
  }

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

} // namespace
} // namespace howling
