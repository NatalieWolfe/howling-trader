#include "services/simulation/mcp/service.h"

#include <chrono>
#include <cstdint>
#include <string>

#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "google/protobuf/timestamp.pb.h"
#include "grpcpp/support/status.h"
#include "services/mcp/dispatcher.h"
#include "services/proto/simulation_service.pb.h"
#include "services/simulation/mcp/mock_simulation_service_stub.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::simulation_mcp {
namespace {

using ::testing::_;
using ::testing::DoAll;
using ::testing::HasSubstr;
using ::testing::Return;
using ::testing::SaveArg;
using ::testing::SetArgPointee;
using ::testing::StrictMock;

std::int64_t make_utc_seconds(
    int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  const std::chrono::sys_seconds timestamp = date + std::chrono::hours{hour} +
      std::chrono::minutes{minute} + std::chrono::seconds{second};
  return timestamp.time_since_epoch().count();
}

class SimulationMcpServiceTest : public ::testing::Test {
protected:
  SimulationMcpServiceTest() : _service(_stub) {}

  StrictMock<mock_simulation_service_stub> _stub;
  simulation_mcp_service _service;
};

TEST_F(SimulationMcpServiceTest, InitializeAndListsExposeSimulateToolOnly) {
  EXPECT_EQ(_service.dispatcher().tool_count(), 1U);
  EXPECT_EQ(_service.dispatcher().resource_count(), 0U);

  const mcp::dispatch_result initialize_result = _service.dispatch(
      R"json({"jsonrpc":"2.0","id":1,"method":"initialize"})json");
  ASSERT_TRUE(initialize_result.has_response());
  const Json::Value& initialize_payload =
      (*initialize_result.response)["result"];
  EXPECT_EQ(initialize_payload["protocolVersion"].asString(), "2025-03-26");
  EXPECT_EQ(
      initialize_payload["serverInfo"]["name"].asString(),
      "howling-simulation-mcp");
  EXPECT_EQ(initialize_payload["serverInfo"]["version"].asString(), "1.0.0");

  const mcp::dispatch_result tools_list = _service.dispatch(
      R"json({"jsonrpc":"2.0","id":2,"method":"tools/list"})json");
  ASSERT_TRUE(tools_list.has_response());
  const Json::Value& tools = (*tools_list.response)["result"]["tools"];
  ASSERT_EQ(tools.size(), 1U);
  EXPECT_EQ(tools[0]["name"].asString(), "simulate");
  EXPECT_TRUE(tools[0]["annotations"]["readOnlyHint"].asBool());
  EXPECT_TRUE(tools[0]["inputSchema"].isObject());

  const mcp::dispatch_result resources_list = _service.dispatch(
      R"json({"jsonrpc":"2.0","id":3,"method":"resources/list"})json");
  ASSERT_TRUE(resources_list.has_response());
  const Json::Value& resources =
      (*resources_list.response)["result"]["resources"];
  EXPECT_TRUE(resources.isArray());
  EXPECT_EQ(resources.size(), 0U);
}

TEST_F(SimulationMcpServiceTest, ToolsCallSimulateSucceedsWithProtoJson) {
  SimulateResponse response;
  response.set_final_balance(10250.5);
  trading::TradeRecord* trade = response.add_trades();
  trade->set_symbol(stock::NVDA);
  trade->mutable_executed_at()->set_seconds(
      make_utc_seconds(2026, 3, 15, 14, 30, 0));
  trade->set_action(trading::BUY);
  trade->set_price(125.0);
  trade->set_quantity(10);
  trade->set_confidence(0.9);
  trade->set_dry_run(true);

  SimulateRequest captured_request;
  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(DoAll(
          SaveArg<1>(&captured_request),
          SetArgPointee<2>(response),
          Return(grpc::Status::OK)));

  const mcp::dispatch_result result = _service.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 10,
    "method": "tools/call",
    "params": {
      "name": "simulate",
      "arguments": {
        "symbol": "NVDA",
        "analyzer": {"howling": {}},
        "startAt": "2026-03-15T14:00:00Z",
        "endAt": "2026-03-15T20:00:00Z",
        "initialBalance": 10000.0
      }
    }
  })json");
  ASSERT_TRUE(result.has_response());

  EXPECT_EQ(captured_request.symbol(), stock::NVDA);
  EXPECT_EQ(captured_request.analyzer().type_case(), Analyzer::kHowling);
  EXPECT_EQ(
      captured_request.start_at().seconds(),
      make_utc_seconds(2026, 3, 15, 14, 0, 0));
  EXPECT_EQ(
      captured_request.end_at().seconds(),
      make_utc_seconds(2026, 3, 15, 20, 0, 0));
  EXPECT_DOUBLE_EQ(captured_request.initial_balance(), 10000.0);

  const Json::Value& payload = (*result.response)["result"];
  EXPECT_FALSE(payload["isError"].asBool());
  ASSERT_EQ(payload["content"].size(), 1U);
  EXPECT_EQ(payload["content"][0]["type"].asString(), "text");

  const Json::Value body = to_json(payload["content"][0]["text"].asString());
  EXPECT_DOUBLE_EQ(body["finalBalance"].asDouble(), 10250.5);
  ASSERT_EQ(body["trades"].size(), 1U);
  EXPECT_EQ(body["trades"][0]["symbol"].asString(), "NVDA");
  EXPECT_EQ(body["trades"][0]["executedAt"].asString(), "2026-03-15T14:30:00Z");
  EXPECT_EQ(body["trades"][0]["action"].asString(), "BUY");
  EXPECT_EQ(body["trades"][0]["quantity"].asString(), "10");
  EXPECT_TRUE(body["trades"][0]["dryRun"].asBool());
}

TEST_F(SimulationMcpServiceTest, ToolsCallUnknownToolReturnsInvalidParams) {
  for (const std::string& tool_name :
       {std::string("get_candles"), std::string("unknown")}) {
    Json::Value request(Json::objectValue);
    request["jsonrpc"] = "2.0";
    request["id"] = 20;
    request["method"] = "tools/call";
    request["params"]["name"] = tool_name;
    request["params"]["arguments"] = Json::Value(Json::objectValue);

    const mcp::dispatch_result result =
        _service.dispatch(howling::to_string(request));
    ASSERT_TRUE(result.has_response());
    const Json::Value& error = (*result.response)["error"];
    EXPECT_EQ(error["code"].asInt(), mcp::JSONRPC_INVALID_PARAMS);
    EXPECT_THAT(error["message"].asString(), HasSubstr(tool_name));
  }
}

TEST_F(
    SimulationMcpServiceTest,
    ToolsCallHandlesInvalidProtoJsonAndGrpcErrorsDeterministically) {
  // Invalid ProtoJSON arguments produce an MCP tool result with isError: true.
  const mcp::dispatch_result invalid_protojson = _service.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 30,
    "method": "tools/call",
    "params": {
      "name": "simulate",
      "arguments": {
        "symbol": "nvda",
        "analyzer": {"howling": {}},
        "startAt": "2026-03-15T14:00:00Z",
        "endAt": "2026-03-15T20:00:00Z",
        "initialBalance": 10000.0
      }
    }
  })json");
  ASSERT_TRUE(invalid_protojson.has_response());
  EXPECT_TRUE((*invalid_protojson.response)["result"]["isError"].asBool());
  EXPECT_FALSE((*invalid_protojson.response)["result"]["content"][0]["text"]
                   .asString()
                   .empty());

  // Non-object arguments are rejected by mcp_dispatcher with INVALID_PARAMS.
  const mcp::dispatch_result non_object_args = _service.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 31,
    "method": "tools/call",
    "params": {
      "name": "simulate",
      "arguments": [1, 2, 3]
    }
  })json");
  ASSERT_TRUE(non_object_args.has_response());
  EXPECT_EQ(
      (*non_object_args.response)["error"]["code"].asInt(),
      mcp::JSONRPC_INVALID_PARAMS);

  // gRPC error statuses propagate deterministically with isError: true.
  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(Return(
          grpc::Status(
              grpc::StatusCode::INVALID_ARGUMENT,
              "initial_balance must be positive")));

  const mcp::dispatch_result grpc_error = _service.dispatch(R"json({
    "jsonrpc": "2.0",
    "id": 32,
    "method": "tools/call",
    "params": {
      "name": "simulate",
      "arguments": {
        "symbol": "NVDA",
        "analyzer": {"howling": {}},
        "startAt": "2026-03-15T14:00:00Z",
        "endAt": "2026-03-15T20:00:00Z",
        "initialBalance": -5.0
      }
    }
  })json");
  ASSERT_TRUE(grpc_error.has_response());
  EXPECT_TRUE((*grpc_error.response)["result"]["isError"].asBool());
  const std::string error_text =
      (*grpc_error.response)["result"]["content"][0]["text"].asString();
  EXPECT_THAT(error_text, HasSubstr("INVALID_ARGUMENT"));
  EXPECT_THAT(error_text, HasSubstr("initial_balance must be positive"));
}

} // namespace
} // namespace howling::simulation_mcp
