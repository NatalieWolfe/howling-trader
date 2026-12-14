#include "tooling/cc_proto_jsonrpc/schema_builder.h"

#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "absl/strings/string_view.h"
#include "google/protobuf/compiler/parser.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/duration.pb.h"
#include "google/protobuf/io/tokenizer.h"
#include "google/protobuf/io/zero_copy_stream_impl_lite.h"
#include "google/protobuf/timestamp.pb.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::cc_proto_jsonrpc {
namespace {

class recording_error_collector final :
    public google::protobuf::io::ErrorCollector {
public:
  void RecordError(
      int line,
      google::protobuf::io::ColumnNumber column,
      absl::string_view message) override {
    _errors.push_back(std::format("{}:{}: {}", line, column, message));
  }

  [[nodiscard]] const std::vector<std::string>& errors() const {
    return _errors;
  }

private:
  std::vector<std::string> _errors;
};

std::set<std::string> json_array_to_set(const Json::Value& array) {
  std::set<std::string> values;
  for (const Json::Value& item : array) values.insert(item.asString());
  return values;
}

class SchemaBuilderTest : public ::testing::Test {
protected:
  const google::protobuf::FileDescriptor*
  parse_proto(std::string_view filename, std::string_view proto_text) {
    google::protobuf::io::ArrayInputStream input(
        proto_text.data(), static_cast<int>(proto_text.size()));
    recording_error_collector errors;
    google::protobuf::io::Tokenizer tokenizer(&input, &errors);
    google::protobuf::compiler::Parser parser;
    parser.RecordErrorsTo(&errors);

    google::protobuf::FileDescriptorProto file_proto;
    file_proto.set_name(std::string(filename));
    EXPECT_TRUE(parser.Parse(&tokenizer, &file_proto));
    EXPECT_TRUE(errors.errors().empty());
    return _pool.BuildFile(file_proto);
  }

  void register_well_known_protos() {
    google::protobuf::FileDescriptorProto timestamp_proto;
    google::protobuf::Timestamp::descriptor()->file()->CopyTo(&timestamp_proto);
    ASSERT_NE(_pool.BuildFile(timestamp_proto), nullptr);

    google::protobuf::FileDescriptorProto duration_proto;
    google::protobuf::Duration::descriptor()->file()->CopyTo(&duration_proto);
    ASSERT_NE(_pool.BuildFile(duration_proto), nullptr);
  }

  google::protobuf::DescriptorPool _pool;
};

TEST_F(SchemaBuilderTest, BuildsScalarsCommentsRequiredTimestampAndDuration) {
  register_well_known_protos();
  const google::protobuf::FileDescriptor* file =
      parse_proto("demo/request.proto", R"proto(
        syntax = "proto3";
        package demo;
        import "google/protobuf/duration.proto";
        import "google/protobuf/timestamp.proto";

        // Request to run a demo job
        // across wrapped lines.
        //
        // Extra details omitted from brief description.
        message RunRequest {
          // Required. Name of the job.
          string job_name = 1;
          // Optional. Retry budget for the job.
          optional int32 max_retries = 2;
          // Start timestamp. Required.
          google.protobuf.Timestamp start_at = 3;
          // Maximum execution duration. Optional. Default 30s.
          google.protobuf.Duration timeout = 4;
          // Large identifier.
          int64 request_id = 5;
          // Feature flags.
          map<string, bool> flags = 6;
          // Threshold list.
          repeated double thresholds = 7;
        }
      )proto");
  ASSERT_NE(file, nullptr);

  const Json::Value schema =
      build_message_schema(*file->FindMessageTypeByName("RunRequest"));

  EXPECT_EQ(schema["type"].asString(), "object");
  EXPECT_FALSE(schema["additionalProperties"].asBool());
  EXPECT_EQ(schema["$comment"].asString(), "Source proto: demo/request.proto");
  EXPECT_EQ(
      schema["description"].asString(),
      "Request to run a demo job across wrapped lines.");
  EXPECT_EQ(
      json_array_to_set(schema["required"]),
      (std::set<std::string>{"jobName", "startAt"}));

  EXPECT_EQ(schema["properties"]["jobName"]["type"].asString(), "string");
  EXPECT_EQ(
      schema["properties"]["jobName"]["description"].asString(),
      "Name of the job.");
  EXPECT_EQ(schema["properties"]["maxRetries"]["type"].asString(), "integer");
  EXPECT_EQ(
      schema["properties"]["maxRetries"]["description"].asString(),
      "Retry budget for the job.");
  EXPECT_FALSE(schema.isMember("allOf"));
  EXPECT_EQ(schema["properties"]["startAt"]["type"].asString(), "string");
  EXPECT_EQ(schema["properties"]["startAt"]["format"].asString(), "date-time");
  EXPECT_EQ(
      schema["properties"]["startAt"]["description"].asString(),
      "Start timestamp.");
  EXPECT_EQ(schema["properties"]["timeout"]["type"].asString(), "string");
  EXPECT_EQ(
      schema["properties"]["timeout"]["pattern"].asString(),
      R"(^-?[0-9]+(\.[0-9]{1,9})?s$)");
  EXPECT_EQ(
      schema["properties"]["timeout"]["description"].asString(),
      "Maximum execution duration. Default 30s.");
  EXPECT_EQ(
      json_array_to_set(schema["properties"]["requestId"]["type"]),
      (std::set<std::string>{"string", "integer"}));
  EXPECT_EQ(schema["properties"]["flags"]["type"].asString(), "object");
  EXPECT_EQ(
      schema["properties"]["flags"]["additionalProperties"]["type"].asString(),
      "boolean");
  EXPECT_EQ(schema["properties"]["thresholds"]["type"].asString(), "array");
  EXPECT_EQ(
      schema["properties"]["thresholds"]["items"]["type"].asString(), "number");
}

TEST_F(SchemaBuilderTest, ExcludesUnspecifiedZeroEnumAndHandlesPureOneof) {
  const google::protobuf::FileDescriptor* file =
      parse_proto("strategy.proto", R"proto(
        syntax = "proto3";
        package demo;

        enum Symbol {
          SYMBOL_UNSPECIFIED = 0;
          AAPL = 1;
          NVDA = 2;
        }

        message Strategy {
          message Fast {
            // Required. Window length.
            int32 window = 1;
          }
          message Slow {}
          oneof kind {
            // Fast strategy variant.
            Fast fast = 1;
            // Slow strategy variant.
            Slow slow = 2;
          }
        }

        message Envelope {
          // Required. Target symbol.
          Symbol symbol = 1;
          // Required. Strategy selection.
          Strategy strategy = 2;
        }
      )proto");
  ASSERT_NE(file, nullptr);

  const Json::Value schema =
      build_message_schema(*file->FindMessageTypeByName("Envelope"));

  EXPECT_EQ(
      json_array_to_set(schema["properties"]["symbol"]["enum"]),
      (std::set<std::string>{"AAPL", "NVDA"}));

  const Json::Value& strategy = schema["properties"]["strategy"];
  EXPECT_EQ(strategy["title"].asString(), "kind");
  EXPECT_EQ(strategy["minProperties"].asInt(), 1);
  EXPECT_EQ(strategy["maxProperties"].asInt(), 1);
  EXPECT_EQ(
      strategy["properties"]["fast"]["description"].asString(),
      "Fast strategy variant.");
  EXPECT_EQ(
      json_array_to_set(strategy["properties"]["fast"]["required"]),
      (std::set<std::string>{"window"}));
}

TEST_F(SchemaBuilderTest, EmitsDefsAndRefsForRecursiveMessages) {
  const google::protobuf::FileDescriptor* file =
      parse_proto("expr.proto", R"proto(
        syntax = "proto3";
        package demo;

        message Expr {
          message AllOf {
            // Required. Child expressions.
            repeated Expr children = 1;
          }
          message Leaf {
            // Required. Literal value.
            double threshold = 1;
          }
          oneof node {
            AllOf all_of = 1;
            Leaf leaf = 2;
          }
        }

        message Wrapper {
          // Required. Root expression.
          Expr root = 1;
        }
      )proto");
  ASSERT_NE(file, nullptr);

  const Json::Value schema =
      build_message_schema(*file->FindMessageTypeByName("Wrapper"));

  EXPECT_EQ(
      schema["properties"]["root"]["$ref"].asString(), "#/$defs/demo.Expr");
  ASSERT_TRUE(schema["$defs"].isMember("demo.Expr"));
  const Json::Value& expr_def = schema["$defs"]["demo.Expr"];
  EXPECT_EQ(expr_def["title"].asString(), "node");
  EXPECT_EQ(expr_def["minProperties"].asInt(), 1);
  EXPECT_EQ(expr_def["maxProperties"].asInt(), 1);
  EXPECT_EQ(
      expr_def["properties"]["allOf"]["properties"]["children"]["items"]["$ref"]
          .asString(),
      "#/$defs/demo.Expr");
}

TEST_F(SchemaBuilderTest, HandlesMixedOneofMessageWithTitleAndLinearBranches) {
  const google::protobuf::FileDescriptor* file =
      parse_proto("mixed.proto", R"proto(
        syntax = "proto3";
        package demo;

        message Query {
          // Required. Query label.
          string label = 1;
          // Optional pagination filter.
          oneof filter {
            int32 limit = 2;
            string cursor = 3;
          }
        }
      )proto");
  ASSERT_NE(file, nullptr);

  const Json::Value schema =
      build_message_schema(*file->FindMessageTypeByName("Query"));

  EXPECT_FALSE(schema.isMember("minProperties"));
  ASSERT_TRUE(schema["allOf"].isArray());
  ASSERT_EQ(schema["allOf"].size(), 1U);
  const Json::Value& filter_constraint = schema["allOf"][0];
  EXPECT_EQ(filter_constraint["title"].asString(), "filter");
  EXPECT_EQ(
      filter_constraint["description"].asString(),
      "Optional pagination filter.");
  ASSERT_TRUE(filter_constraint["oneOf"].isArray());
  ASSERT_EQ(filter_constraint["oneOf"].size(), 3U);
  EXPECT_FALSE(filter_constraint["oneOf"][0].isMember("not"));
  EXPECT_FALSE(filter_constraint["oneOf"][1].isMember("not"));
  EXPECT_TRUE(filter_constraint["oneOf"][2].isMember("not"));
}

} // namespace
} // namespace howling::cc_proto_jsonrpc
