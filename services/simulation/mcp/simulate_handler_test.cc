#include "services/simulation/mcp/simulate_handler.h"

#include <chrono>
#include <set>
#include <stdexcept>
#include <string>

#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "google/protobuf/descriptor.h"
#include "services/mcp/tool_handler.h"
#include "services/simulation/mcp/mock_simulation_service_stub.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::simulation_mcp {
namespace {

using ::testing::StrictMock;

std::set<std::string> json_array_to_string_set(const Json::Value& array) {
  std::set<std::string> values;
  for (const Json::Value& item : array) { values.insert(item.asString()); }
  return values;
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

  // Verify analyzer oneof schema covers all 14 variants and nested enums.
  const Json::Value& analyzer_schema = schema["properties"]["analyzer"];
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

TEST_F(SimulateHandlerTest, CallThrowsLogicErrorWhenUnimplemented) {
  simulate_handler handler(_stub);

  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::objectValue)), std::logic_error);
}

} // namespace
} // namespace howling::simulation_mcp
