#include "services/simulation/mcp/simulate_handler.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/timestamp.pb.h"
#include "google/protobuf/util/json_util.h"
#include "google/protobuf/util/message_differencer.h"
#include "grpcpp/client_context.h"
#include "grpcpp/support/status.h"
#include "services/mcp/tool_handler.h"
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

std::set<std::string> json_array_to_string_set(const Json::Value& array) {
  std::set<std::string> values;
  for (const Json::Value& item : array) values.insert(item.asString());
  return values;
}

// Resolves a local JSON Schema `$ref` pointer against the root schema's `$defs`
// map. Recursive protobuf messages (such as `howling.Analyzer` and
// `howling.Analyzer.Logical.Condition`) cannot be inlined without infinite
// nesting, so the schema generator defines each recursive message once under
// `root["$defs"][<full_name>]` and references it via
// `{"$ref": "#/$defs/<full_name>"}` per JSON Schema 2020-12:
// https://json-schema.org/understanding-json-schema/structuring.
const Json::Value&
resolve_schema_ref(const Json::Value& root, const Json::Value& node) {
  constexpr std::string_view DEFS_PREFIX = "#/$defs/";
  if (!node.isObject() || !node.isMember("$ref")) return node;
  const std::string ref = node["$ref"].asString();
  if (!ref.starts_with(DEFS_PREFIX)) return node;
  return root["$defs"][ref.substr(DEFS_PREFIX.size())];
}

Json::Value make_base_camel_case_request() {
  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "NVDA";
  arguments["startAt"] = "2026-03-15T14:00:00Z";
  arguments["endAt"] = "2026-03-15T20:00:00Z";
  arguments["initialBalance"] = 10000.0;
  Json::Value analyzer(Json::objectValue);
  analyzer["howling"] = Json::Value(Json::objectValue);
  arguments["analyzer"] = analyzer;
  return arguments;
}

std::int64_t make_utc_seconds(
    int year, int month, int day, int hour, int minute, int second) {
  const std::chrono::sys_days date = std::chrono::year{year} /
      std::chrono::month{static_cast<unsigned>(month)} /
      std::chrono::day{static_cast<unsigned>(day)};
  const std::chrono::sys_seconds timestamp = date + std::chrono::hours{hour} +
      std::chrono::minutes{minute} + std::chrono::seconds{second};
  return timestamp.time_since_epoch().count();
}

class SimulateHandlerTest : public ::testing::Test {
protected:
  StrictMock<mock_simulation_service_stub> _stub;
};

TEST_F(SimulateHandlerTest, RejectsNegativeRpcTimeout) {
  EXPECT_THROW(
      (void)simulate_handler(
          _stub,
          simulate_handler_options{
              .rpc_timeout = std::chrono::milliseconds{-1}}),
      std::invalid_argument);
}

TEST_F(SimulateHandlerTest, ExposesMetadataAndAnnotations) {
  simulate_handler handler(_stub);

  EXPECT_EQ(handler.name(), "simulate");
  EXPECT_FALSE(handler.description().empty());

  const mcp::tool_annotations annotations = handler.annotations();
  EXPECT_EQ(annotations.read_only_hint, true);
  EXPECT_EQ(annotations.destructive_hint, false);
  EXPECT_EQ(annotations.idempotent_hint, true);
  EXPECT_EQ(annotations.open_world_hint, false);
}

TEST_F(SimulateHandlerTest, InputSchemaExposesStrictContract) {
  simulate_handler handler(_stub);

  const Json::Value schema = handler.input_schema();
  EXPECT_EQ(schema["type"].asString(), "object");
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_EQ(
      schema["$comment"].asString(),
      "Source proto: services/proto/simulation_service.proto");
  EXPECT_EQ(
      schema["description"].asString(),
      "Request to run a historical trading simulation.");

  const std::set<std::string> required =
      json_array_to_string_set(schema["required"]);
  EXPECT_EQ(
      required,
      (std::set<std::string>{
          "symbol", "analyzer", "startAt", "endAt", "initialBalance"}));

  // Verify symbol enum matches stock::Symbol excluding SYMBOL_UNSPECIFIED.
  const Json::Value& symbol_schema = schema["properties"]["symbol"];
  EXPECT_EQ(symbol_schema["type"].asString(), "string");
  const std::set<std::string> schema_symbols =
      json_array_to_string_set(symbol_schema["enum"]);
  EXPECT_FALSE(schema_symbols.contains("SYMBOL_UNSPECIFIED"));

  std::set<std::string> expected_symbols;
  const google::protobuf::EnumDescriptor* symbol_descriptor =
      stock::Symbol_descriptor();
  for (int i = 0; i < symbol_descriptor->value_count(); ++i) {
    const google::protobuf::EnumValueDescriptor* value =
        symbol_descriptor->value(i);
    if (value->number() != stock::SYMBOL_UNSPECIFIED) {
      expected_symbols.insert(std::string(value->name()));
    }
  }
  EXPECT_EQ(schema_symbols, expected_symbols);

  // Verify timestamp and initial balance constraints.
  EXPECT_EQ(schema["properties"]["startAt"]["type"].asString(), "string");
  EXPECT_EQ(schema["properties"]["startAt"]["format"].asString(), "date-time");
  EXPECT_EQ(schema["properties"]["endAt"]["type"].asString(), "string");
  EXPECT_EQ(schema["properties"]["endAt"]["format"].asString(), "date-time");
  EXPECT_EQ(
      schema["properties"]["initialBalance"]["type"].asString(), "number");
  EXPECT_EQ(
      schema["properties"]["initialBalance"]["description"].asString(),
      "Starting simulation cash balance (must be positive).");

  // Verify analyzer oneof schema covers all 15 variants and nested enums.
  const Json::Value& analyzer_ref = schema["properties"]["analyzer"];
  EXPECT_EQ(analyzer_ref["$ref"].asString(), "#/$defs/howling.Analyzer");
  const Json::Value& analyzer_schema = resolve_schema_ref(schema, analyzer_ref);
  EXPECT_EQ(analyzer_schema["type"].asString(), "object");
  EXPECT_FALSE(analyzer_schema["additionalProperties"].asBool());
  EXPECT_EQ(analyzer_schema["title"].asString(), "type");
  EXPECT_EQ(analyzer_schema["minProperties"].asInt(), 1);
  EXPECT_EQ(analyzer_schema["maxProperties"].asInt(), 1);

  const std::set<std::string> expected_variants{
      "atr",
      "bollinger",
      "cmf",
      "emaRibbon",
      "gapMomentum",
      "howling",
      "logical",
      "macd",
      "marketHours",
      "noop",
      "pivotPoints",
      "profit",
      "rsi",
      "vwap",
      "zigZag"};
  std::set<std::string> schema_variants;
  for (const std::string& key :
       analyzer_schema["properties"].getMemberNames()) {
    schema_variants.insert(key);
  }
  EXPECT_EQ(schema_variants, expected_variants);

  const Json::Value& logical_schema = analyzer_schema["properties"]["logical"];
  EXPECT_EQ(logical_schema["type"].asString(), "object");
  EXPECT_FALSE(logical_schema["additionalProperties"].asBool());
  EXPECT_EQ(logical_schema["title"].asString(), "kind");
  EXPECT_EQ(logical_schema["minProperties"].asInt(), 1);
  EXPECT_EQ(logical_schema["maxProperties"].asInt(), 1);
  std::set<std::string> schema_logical_kinds;
  for (const std::string& key : logical_schema["properties"].getMemberNames()) {
    schema_logical_kinds.insert(key);
  }
  EXPECT_EQ(
      schema_logical_kinds,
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
      logical_schema["properties"]["filter"]["properties"]["child"]["$ref"]
          .asString(),
      "#/$defs/howling.Analyzer");
  const Json::Value& condition_ref =
      logical_schema["properties"]["conditional"]["properties"]["condition"];
  EXPECT_EQ(
      condition_ref["$ref"].asString(),
      "#/$defs/howling.Analyzer.Logical.Condition");
  const Json::Value& condition_schema =
      resolve_schema_ref(schema, condition_ref);
  EXPECT_EQ(condition_schema["title"].asString(), "kind");
  EXPECT_EQ(
      condition_schema["properties"]["not"]["$ref"].asString(),
      "#/$defs/howling.Analyzer.Logical.Condition");

  const std::set<std::string> expected_periods{"ONE", "FIVE", "TWENTY"};
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["atr"]["properties"]["candlePeriod"]
                         ["enum"]),
      expected_periods);
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["cmf"]["properties"]["period"]["enum"]),
      expected_periods);
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["emaRibbon"]["properties"]
                         ["candlePeriod"]["enum"]),
      expected_periods);
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["macd"]["properties"]["period"]
                         ["enum"]),
      expected_periods);
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["rsi"]["properties"]["candlePeriod"]
                         ["enum"]),
      expected_periods);
  EXPECT_EQ(
      json_array_to_string_set(
          analyzer_schema["properties"]["vwap"]["properties"]["mode"]["enum"]),
      (std::set<std::string>{"TREND_FILTER", "MEAN_REVERSION"}));
}

TEST_F(SimulateHandlerTest, TranslatesCamelCaseRequestWithOffsetTimestamp) {
  simulate_handler handler(_stub);

  Json::Value arguments(Json::objectValue);
  arguments["symbol"] = "NVDA";
  arguments["startAt"] = "2026-03-15T10:00:00.123456789-04:00";
  arguments["endAt"] = "2026-03-15T20:00:00Z";
  arguments["initialBalance"] = 25000.5;

  Json::Value ema_ribbon(Json::objectValue);
  Json::Value periods(Json::arrayValue);
  periods.append(9);
  periods.append(21);
  periods.append(50);
  ema_ribbon["periods"] = periods;
  ema_ribbon["minSpreadRatio"] = 0.0025;
  ema_ribbon["confidenceScaler"] = 80.0;
  ema_ribbon["candlePeriod"] = "FIVE";
  arguments["analyzer"]["emaRibbon"] = ema_ribbon;

  SimulateRequest captured_request;
  SimulateResponse response;
  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(DoAll(
          SaveArg<1>(&captured_request),
          SetArgPointee<2>(response),
          Return(grpc::Status::OK)));

  const mcp::tool_result result = handler.call(arguments);
  EXPECT_TRUE(result.is_ok);

  EXPECT_EQ(captured_request.symbol(), stock::NVDA);
  EXPECT_EQ(
      captured_request.start_at().seconds(),
      make_utc_seconds(2026, 3, 15, 14, 0, 0));
  EXPECT_EQ(captured_request.start_at().nanos(), 123456789);
  EXPECT_EQ(
      captured_request.end_at().seconds(),
      make_utc_seconds(2026, 3, 15, 20, 0, 0));
  EXPECT_EQ(captured_request.end_at().nanos(), 0);
  EXPECT_DOUBLE_EQ(captured_request.initial_balance(), 25000.5);

  ASSERT_TRUE(captured_request.has_analyzer());
  ASSERT_EQ(captured_request.analyzer().type_case(), Analyzer::kEmaRibbon);
  const Analyzer::EmaRibbon& parsed_ribbon =
      captured_request.analyzer().ema_ribbon();
  ASSERT_EQ(parsed_ribbon.periods_size(), 3);
  EXPECT_EQ(parsed_ribbon.periods(0), 9);
  EXPECT_EQ(parsed_ribbon.periods(1), 21);
  EXPECT_EQ(parsed_ribbon.periods(2), 50);
  EXPECT_DOUBLE_EQ(parsed_ribbon.min_spread_ratio(), 0.0025);
  EXPECT_DOUBLE_EQ(parsed_ribbon.confidence_scaler(), 80.0);
  EXPECT_EQ(parsed_ribbon.candle_period(), Analyzer::FIVE);
}

TEST_F(SimulateHandlerTest, TranslatesSnakeCaseRequestAndNestedAnalyzers) {
  simulate_handler handler(_stub);

  {
    Json::Value arguments(Json::objectValue);
    arguments["symbol"] = "AAPL";
    arguments["start_at"] = "2026-03-15T14:00:00Z";
    arguments["end_at"] = "2026-03-15T18:30:00+02:00";
    arguments["initial_balance"] = 10000.0;
    arguments["analyzer"]["vwap"]["mode"] = "MEAN_REVERSION";
    arguments["analyzer"]["vwap"]["deviation_threshold"] = 0.005;
    arguments["analyzer"]["vwap"]["min_candles"] = 12;
    arguments["analyzer"]["vwap"]["include_extended_hours"] = true;

    SimulateRequest captured_request;
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce(
            DoAll(SaveArg<1>(&captured_request), Return(grpc::Status::OK)));

    const mcp::tool_result result = handler.call(arguments);
    EXPECT_TRUE(result.is_ok);
    EXPECT_EQ(captured_request.symbol(), stock::AAPL);
    EXPECT_EQ(
        captured_request.end_at().seconds(),
        make_utc_seconds(2026, 3, 15, 16, 30, 0));
    EXPECT_DOUBLE_EQ(captured_request.initial_balance(), 10000.0);
    ASSERT_EQ(captured_request.analyzer().type_case(), Analyzer::kVwap);
    EXPECT_EQ(
        captured_request.analyzer().vwap().mode(),
        Analyzer::Vwap::MEAN_REVERSION);
    EXPECT_DOUBLE_EQ(
        captured_request.analyzer().vwap().deviation_threshold(), 0.005);
    EXPECT_EQ(captured_request.analyzer().vwap().min_candles(), 12);
    EXPECT_TRUE(captured_request.analyzer().vwap().include_extended_hours());
  }

  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"].clear();
    arguments["analyzer"]["atr"]["period"] = 10;
    arguments["analyzer"]["atr"]["baselinePeriod"] = 40;
    arguments["analyzer"]["atr"]["highVolatilityRatio"] = 1.8;
    arguments["analyzer"]["atr"]["candlePeriod"] = "TWENTY";

    SimulateRequest captured_request;
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce(
            DoAll(SaveArg<1>(&captured_request), Return(grpc::Status::OK)));

    const mcp::tool_result result = handler.call(arguments);
    EXPECT_TRUE(result.is_ok);
    ASSERT_EQ(captured_request.analyzer().type_case(), Analyzer::kAtr);
    EXPECT_EQ(captured_request.analyzer().atr().period(), 10);
    EXPECT_EQ(captured_request.analyzer().atr().baseline_period(), 40);
    EXPECT_DOUBLE_EQ(
        captured_request.analyzer().atr().high_volatility_ratio(), 1.8);
    EXPECT_EQ(
        captured_request.analyzer().atr().candle_period(), Analyzer::TWENTY);
  }
}

TEST_F(SimulateHandlerTest, AcceptsAllAnalyzerVariants) {
  struct analyzer_case {
    std::string_view key;
    Analyzer::TypeCase expected_type;
  };
  constexpr std::array<analyzer_case, 15> cases{{
      {"atr", Analyzer::kAtr},
      {"bollinger", Analyzer::kBollinger},
      {"cmf", Analyzer::kCmf},
      {"emaRibbon", Analyzer::kEmaRibbon},
      {"gapMomentum", Analyzer::kGapMomentum},
      {"howling", Analyzer::kHowling},
      {"logical", Analyzer::kLogical},
      {"macd", Analyzer::kMacd},
      {"marketHours", Analyzer::kMarketHours},
      {"noop", Analyzer::kNoop},
      {"pivotPoints", Analyzer::kPivotPoints},
      {"profit", Analyzer::kProfit},
      {"rsi", Analyzer::kRsi},
      {"vwap", Analyzer::kVwap},
      {"zigZag", Analyzer::kZigZag},
  }};

  simulate_handler handler(_stub);
  for (const analyzer_case& test_case : cases) {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"].clear();
    arguments["analyzer"][std::string(test_case.key)] =
        Json::Value(Json::objectValue);

    SimulateRequest captured_request;
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce(
            DoAll(SaveArg<1>(&captured_request), Return(grpc::Status::OK)));

    const mcp::tool_result result = handler.call(arguments);
    EXPECT_TRUE(result.is_ok) << test_case.key;
    EXPECT_EQ(captured_request.analyzer().type_case(), test_case.expected_type)
        << test_case.key;
  }
}

TEST_F(SimulateHandlerTest, RoundTripsNestedLogicalAnalyzerProtoJson) {
  SimulateRequest original;
  original.set_symbol(stock::NVDA);
  original.mutable_start_at()->set_seconds(
      make_utc_seconds(2026, 3, 15, 14, 0, 0));
  original.mutable_end_at()->set_seconds(
      make_utc_seconds(2026, 3, 15, 20, 0, 0));
  original.set_initial_balance(15000.0);

  Analyzer::Logical::Scope* scope =
      original.mutable_analyzer()->mutable_logical()->mutable_scope();
  (*scope->mutable_signals())["rsi_fast"].mutable_rsi()->set_candle_period(
      Analyzer::ONE);

  Analyzer::Logical::Gate* gate =
      scope->mutable_body()->mutable_logical()->mutable_gate();
  gate->mutable_gate()->mutable_market_hours();
  gate->add_gated_actions(trading::BUY);
  gate->set_taper_mode(Analyzer::Logical::Gate::MULTIPLICATIVE);

  Analyzer::Logical::Conditional* conditional =
      gate->mutable_target()->mutable_logical()->mutable_conditional();
  Analyzer::Logical::Condition::Group* all_of =
      conditional->mutable_condition()->mutable_all_of();
  all_of->add_conditions()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  Analyzer::Logical::Condition::DecisionMatch* decision =
      all_of->add_conditions()->mutable_not_()->mutable_decision();
  decision->mutable_source()
      ->mutable_logical()
      ->mutable_signal_reference()
      ->set_name("rsi_fast");
  decision->add_actions(trading::HOLD);
  decision->set_minimum_confidence(0.5);
  decision->set_minimum_exclusive(true);

  Analyzer::Logical::Window* window =
      conditional->mutable_then_analyzer()->mutable_logical()->mutable_window();
  window->mutable_child()
      ->mutable_logical()
      ->mutable_signal_reference()
      ->set_name("rsi_fast");
  window->set_size(5);
  window->set_minimum_samples(3);
  window->set_mode(Analyzer::Logical::Window::MAJORITY_VOTE);

  conditional->mutable_else_analyzer()->mutable_noop();

  std::string json_payload;
  ASSERT_TRUE(
      google::protobuf::util::MessageToJsonString(original, &json_payload)
          .ok());

  simulate_handler handler(_stub);
  SimulateRequest captured_request;
  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(DoAll(SaveArg<1>(&captured_request), Return(grpc::Status::OK)));

  const mcp::tool_result result = handler.call(to_json(json_payload));
  EXPECT_TRUE(result.is_ok);
  EXPECT_TRUE(
      google::protobuf::util::MessageDifferencer::Equals(
          original, captured_request));
}

TEST_F(SimulateHandlerTest, SerializesResponseToCanonicalProtoJson) {
  simulate_handler handler(_stub);

  SimulateResponse response;
  response.set_final_balance(10450.75);

  trading::TradeRecord* first_trade = response.add_trades();
  first_trade->set_symbol(stock::NVDA);
  first_trade->mutable_executed_at()->set_seconds(
      make_utc_seconds(2026, 3, 15, 14, 30, 0));
  first_trade->set_action(trading::BUY);
  first_trade->set_price(120.5);
  first_trade->set_quantity(10);
  first_trade->set_confidence(0.85);
  first_trade->set_dry_run(true);

  trading::TradeRecord* second_trade = response.add_trades();
  second_trade->set_symbol(stock::NVDA);
  second_trade->mutable_executed_at()->set_seconds(
      make_utc_seconds(2026, 3, 15, 19, 15, 0));
  second_trade->set_action(trading::SELL);
  second_trade->set_price(125.0);
  second_trade->set_quantity(10);
  second_trade->set_confidence(0.9);
  second_trade->set_dry_run(false);

  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(DoAll(SetArgPointee<2>(response), Return(grpc::Status::OK)));

  const mcp::tool_result result = handler.call(make_base_camel_case_request());
  ASSERT_TRUE(result.is_ok);

  const Json::Value json = to_json(result.text);
  EXPECT_DOUBLE_EQ(json["finalBalance"].asDouble(), 10450.75);
  ASSERT_TRUE(json["trades"].isArray());
  ASSERT_EQ(json["trades"].size(), 2U);

  const Json::Value& buy = json["trades"][0];
  EXPECT_EQ(buy["symbol"].asString(), "NVDA");
  EXPECT_EQ(buy["executedAt"].asString(), "2026-03-15T14:30:00Z");
  EXPECT_EQ(buy["action"].asString(), "BUY");
  EXPECT_DOUBLE_EQ(buy["price"].asDouble(), 120.5);
  EXPECT_TRUE(buy["quantity"].isString());
  EXPECT_EQ(buy["quantity"].asString(), "10");
  EXPECT_DOUBLE_EQ(buy["confidence"].asDouble(), 0.85);
  EXPECT_TRUE(buy["dryRun"].asBool());

  const Json::Value& sell = json["trades"][1];
  EXPECT_EQ(sell["symbol"].asString(), "NVDA");
  EXPECT_EQ(sell["executedAt"].asString(), "2026-03-15T19:15:00Z");
  EXPECT_EQ(sell["action"].asString(), "SELL");
  EXPECT_DOUBLE_EQ(sell["price"].asDouble(), 125.0);
  EXPECT_TRUE(sell["quantity"].isString());
  EXPECT_EQ(sell["quantity"].asString(), "10");
  EXPECT_DOUBLE_EQ(sell["confidence"].asDouble(), 0.9);
  EXPECT_FALSE(sell["dryRun"].asBool());
}

TEST_F(SimulateHandlerTest, SerializesEmptyResponseDeterministically) {
  simulate_handler handler(_stub);

  SimulateResponse empty_response;
  EXPECT_CALL(_stub, Simulate(_, _, _))
      .WillOnce(
          DoAll(SetArgPointee<2>(empty_response), Return(grpc::Status::OK)));

  const mcp::tool_result result = handler.call(make_base_camel_case_request());
  ASSERT_TRUE(result.is_ok);
  EXPECT_EQ(result.text, R"json({"trades":[],"finalBalance":0})json");
}

TEST_F(SimulateHandlerTest, ThrowsToolErrorOnInvalidProtoJsonInputs) {
  simulate_handler handler(_stub);

  // Non-object arguments.
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::arrayValue)), mcp::tool_error);
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::stringValue)), mcp::tool_error);
  EXPECT_THROW((void)handler.call(Json::Value(42)), mcp::tool_error);
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::nullValue)), mcp::tool_error);

  // Unknown top-level field.
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["unknownField"] = true;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Unknown nested analyzer field.
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"]["howling"]["unexpected"] = 1;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Invalid RFC 3339 timestamps (missing timezone offset or malformed).
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["startAt"] = "2026-03-15T14:00:00";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["startAt"] = "not-a-timestamp";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Invalid or lowercase enum names.
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["symbol"] = "nvda";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);

    arguments["symbol"] = "NONEXISTENT_TICKER";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"].clear();
    arguments["analyzer"]["vwap"]["mode"] = "trend_filter";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Multiple oneof analyzer variants populated simultaneously.
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"]["noop"] = Json::Value(Json::objectValue);
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }

  // Wrong field types.
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["initialBalance"] = "abc";
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"].clear();
    arguments["analyzer"]["atr"]["period"] = 14.5;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }
  {
    Json::Value arguments = make_base_camel_case_request();
    arguments["analyzer"].clear();
    arguments["analyzer"]["emaRibbon"]["periods"] = 9;
    EXPECT_THROW((void)handler.call(arguments), mcp::tool_error);
  }
}

TEST_F(SimulateHandlerTest, MapsGrpcErrorStatusesToToolErrors) {
  struct status_case {
    grpc::StatusCode code;
    std::string_view code_name;
    std::string_view message;
  };
  constexpr std::array<status_case, 3> cases{{
      {grpc::StatusCode::INVALID_ARGUMENT,
       "INVALID_ARGUMENT",
       "initial_balance must be positive"},
      {grpc::StatusCode::INTERNAL, "INTERNAL", "database failure"},
      {grpc::StatusCode::UNAVAILABLE, "UNAVAILABLE", "server shutting down"},
  }};

  simulate_handler handler(_stub);
  for (const status_case& test_case : cases) {
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce(Return(
            grpc::Status(test_case.code, std::string(test_case.message))));

    const mcp::tool_result result =
        handler.call(make_base_camel_case_request());
    EXPECT_FALSE(result.is_ok);
    EXPECT_THAT(result.text, HasSubstr(std::string(test_case.code_name)));
    EXPECT_THAT(result.text, HasSubstr(std::string(test_case.message)));
  }
}

TEST_F(SimulateHandlerTest, AppliesRpcTimeoutToClientContextDeadline) {
  // Default zero timeout leaves deadline unset (time_point::max).
  {
    simulate_handler handler(_stub);
    std::chrono::system_clock::time_point captured_deadline;
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce([&captured_deadline](
                      grpc::ClientContext* context,
                      const SimulateRequest& /*request*/,
                      SimulateResponse* /*response*/) {
          captured_deadline = context->deadline();
          return grpc::Status::OK;
        });

    EXPECT_TRUE(handler.call(make_base_camel_case_request()).is_ok);
    EXPECT_EQ(captured_deadline, std::chrono::system_clock::time_point::max());
  }

  // Positive rpc_timeout sets a bounded deadline on grpc::ClientContext.
  {
    constexpr std::chrono::milliseconds timeout{500};
    simulate_handler handler(
        _stub, simulate_handler_options{.rpc_timeout = timeout});
    std::chrono::system_clock::time_point captured_deadline;
    EXPECT_CALL(_stub, Simulate(_, _, _))
        .WillOnce([&captured_deadline](
                      grpc::ClientContext* context,
                      const SimulateRequest& /*request*/,
                      SimulateResponse* /*response*/) {
          captured_deadline = context->deadline();
          return grpc::Status::OK;
        });

    const std::chrono::system_clock::time_point before =
        std::chrono::system_clock::now();
    EXPECT_TRUE(handler.call(make_base_camel_case_request()).is_ok);
    const std::chrono::system_clock::time_point after =
        std::chrono::system_clock::now();

    EXPECT_GE(captured_deadline, before + timeout);
    EXPECT_LE(captured_deadline, after + timeout);
  }
}

} // namespace
} // namespace howling::simulation_mcp
