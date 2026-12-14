#include <set>
#include <stdexcept>
#include <string>

#include "strings/json.h"
#include "tooling/cc_proto_jsonrpc/tests/common.jsonrpc.pb.h"
#include "tooling/cc_proto_jsonrpc/tests/common.pb.h"
#include "tooling/cc_proto_jsonrpc/tests/common.schema.pb.h"
#include "tooling/cc_proto_jsonrpc/tests/service.jsonrpc.pb.h"
#include "tooling/cc_proto_jsonrpc/tests/service.pb.h"
#include "tooling/cc_proto_jsonrpc/tests/service.schema.pb.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::jsonrpc_test {
namespace {

std::set<std::string> json_array_to_set(const Json::Value& array) {
  std::set<std::string> values;
  for (const Json::Value& item : array) values.insert(item.asString());
  return values;
}

TEST(CcProtoJsonRpcTest, RoundTripsProtoJsonConverters) {
  const Json::Value input = howling::to_json(R"json({
    "ticker": "NVDA",
    "filter": {
      "allOf": {
        "children": [
          {"threshold": {"minValue": 1.5}}
        ]
      }
    },
    "startAt": "2026-03-15T14:00:00Z",
    "sampleLimit": 25
  })json");

  const EvaluateRequest request = from_json<EvaluateRequest>(input);
  EXPECT_EQ(request.ticker(), NVDA);
  ASSERT_EQ(request.filter().kind_case(), FilterExpr::kAllOf);
  ASSERT_EQ(request.filter().all_of().children_size(), 1);
  EXPECT_DOUBLE_EQ(
      request.filter().all_of().children(0).threshold().min_value(), 1.5);
  EXPECT_TRUE(request.has_sample_limit());
  EXPECT_EQ(request.sample_limit(), 25);

  const FilterExpr expr =
      from_json<FilterExpr>(R"json({"threshold":{"minValue":2.25}})json");
  EXPECT_DOUBLE_EQ(expr.threshold().min_value(), 2.25);

  EvaluateResponse response;
  response.set_matched_count(42);
  response.set_score(0.75);

  const Json::Value serialized = to_json(response);
  EXPECT_TRUE(serialized["matchedCount"].isString());
  EXPECT_EQ(serialized["matchedCount"].asString(), "42");
  EXPECT_DOUBLE_EQ(serialized["score"].asDouble(), 0.75);
  EXPECT_EQ(
      to_json_string(EvaluateResponse{}),
      R"json({"matchedCount":"0","score":0})json");
}

TEST(CcProtoJsonRpcTest, RejectsInvalidProtoJsonInputs) {
  EXPECT_THROW(
      (void)from_json<EvaluateRequest>(Json::Value(Json::arrayValue)),
      std::invalid_argument);
  EXPECT_THROW(
      (void)from_json<EvaluateRequest>(R"json({"unknownField":true})json"),
      std::invalid_argument);
  EXPECT_THROW(
      (void)from_json<EvaluateRequest>(R"json({"ticker":"nvda"})json"),
      std::invalid_argument);
}

TEST(CcProtoJsonRpcTest, GeneratesSelfContainedSchemasWithCommentsAndRefs) {
  const Json::Value req_schema = json_schema<EvaluateRequest>();
  EXPECT_EQ(req_schema["type"].asString(), "object");
  EXPECT_FALSE(req_schema["additionalProperties"].asBool());
  EXPECT_EQ(
      req_schema["$comment"].asString(),
      "Source proto: tooling/cc_proto_jsonrpc/tests/service.proto");
  EXPECT_EQ(
      req_schema["description"].asString(),
      "Request to evaluate a filter expression on a ticker.");
  EXPECT_EQ(
      json_array_to_set(req_schema["required"]),
      (std::set<std::string>{"ticker", "filter", "startAt"}));
  EXPECT_EQ(
      json_array_to_set(req_schema["properties"]["ticker"]["enum"]),
      (std::set<std::string>{"AAPL", "NVDA"}));
  EXPECT_EQ(
      req_schema["properties"]["startAt"]["format"].asString(), "date-time");
  EXPECT_EQ(
      req_schema["properties"]["sampleLimit"]["type"].asString(), "integer");
  EXPECT_EQ(
      req_schema["properties"]["filter"]["$ref"].asString(),
      "#/$defs/howling.jsonrpc_test.FilterExpr");

  ASSERT_TRUE(req_schema["$defs"].isMember("howling.jsonrpc_test.FilterExpr"));
  const Json::Value& expr_def =
      req_schema["$defs"]["howling.jsonrpc_test.FilterExpr"];
  EXPECT_EQ(expr_def["minProperties"].asInt(), 1);
  EXPECT_EQ(expr_def["maxProperties"].asInt(), 1);
  EXPECT_EQ(
      expr_def["properties"]["threshold"]["properties"]["minValue"]
              ["description"]
                  .asString(),
      "Minimum numeric threshold.");

  const Json::Value standalone_expr_schema = json_schema<FilterExpr>();
  EXPECT_EQ(standalone_expr_schema["minProperties"].asInt(), 1);
  EXPECT_TRUE(
      standalone_expr_schema["$defs"].isMember(
          "howling.jsonrpc_test.FilterExpr"));
}

} // namespace
} // namespace howling::jsonrpc_test
