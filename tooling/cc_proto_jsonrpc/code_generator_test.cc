#include "tooling/cc_proto_jsonrpc/code_generator.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "absl/strings/string_view.h"
#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/compiler/parser.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/io/tokenizer.h"
#include "google/protobuf/io/zero_copy_stream.h"
#include "google/protobuf/io/zero_copy_stream_impl_lite.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling::cc_proto_jsonrpc {
namespace {

using ::testing::HasSubstr;
using ::testing::Not;

class memory_generator_context final :
    public google::protobuf::compiler::GeneratorContext {
public:
  google::protobuf::io::ZeroCopyOutputStream*
  Open(const std::string& filename) override {
    return new google::protobuf::io::StringOutputStream(&_files[filename]);
  }

  [[nodiscard]] const std::map<std::string, std::string>& files() const {
    return _files;
  }

private:
  std::map<std::string, std::string> _files;
};

class noop_error_collector final : public google::protobuf::io::ErrorCollector {
public:
  void RecordError(
      int /*line*/,
      google::protobuf::io::ColumnNumber /*column*/,
      absl::string_view /*message*/) override {}
};

class CodeGeneratorTest : public ::testing::Test {
protected:
  const google::protobuf::FileDescriptor* build_file(
      const std::string& name,
      const std::string& package,
      const std::vector<std::string>& messages) {
    google::protobuf::FileDescriptorProto file_proto;
    file_proto.set_name(name);
    if (!package.empty()) file_proto.set_package(package);
    file_proto.set_syntax("proto3");
    for (const std::string& message : messages) {
      file_proto.add_message_type()->set_name(message);
    }
    const google::protobuf::FileDescriptor* file = _pool.BuildFile(file_proto);
    EXPECT_NE(file, nullptr);
    return file;
  }

  const google::protobuf::FileDescriptor*
  parse_proto(std::string_view name, std::string_view proto_text) {
    google::protobuf::io::ArrayInputStream input(
        proto_text.data(), static_cast<int>(proto_text.size()));
    noop_error_collector errors;
    google::protobuf::io::Tokenizer tokenizer(&input, &errors);
    google::protobuf::compiler::Parser parser;
    parser.RecordErrorsTo(&errors);

    google::protobuf::FileDescriptorProto file_proto;
    file_proto.set_name(std::string(name));
    EXPECT_TRUE(parser.Parse(&tokenizer, &file_proto));
    return _pool.BuildFile(file_proto);
  }

  google::protobuf::DescriptorPool _pool;
  memory_generator_context _context;
  jsonrpc_code_generator _generator;
};

TEST_F(CodeGeneratorTest, SupportsProto3Optional) {
  EXPECT_NE(
      _generator.GetSupportedFeatures() &
          google::protobuf::compiler::CodeGenerator::FEATURE_PROTO3_OPTIONAL,
      0U);
}

TEST_F(CodeGeneratorTest, RejectsUnknownParameter) {
  const google::protobuf::FileDescriptor* file =
      build_file("sample.proto", "sample", {"Ping"});
  std::string error;
  EXPECT_FALSE(_generator.Generate(file, "invalid", &_context, &error));
  EXPECT_FALSE(error.empty());
}

TEST_F(CodeGeneratorTest, GeneratesConverterHeaderAndSourceInPackageNamespace) {
  const google::protobuf::FileDescriptor* file = build_file(
      "services/proto/demo.proto", "howling.demo", {"PingRequest", "Pong"});

  std::string error;
  ASSERT_TRUE(_generator.Generate(file, "converter", &_context, &error))
      << error;
  ASSERT_TRUE(_context.files().contains("services/proto/demo.jsonrpc.pb.h"));
  ASSERT_TRUE(_context.files().contains("services/proto/demo.jsonrpc.pb.cc"));

  const std::string& header =
      _context.files().at("services/proto/demo.jsonrpc.pb.h");
  EXPECT_THAT(header, HasSubstr("#include \"services/proto/demo.pb.h\""));
  EXPECT_THAT(header, HasSubstr("namespace howling::demo {"));
  EXPECT_THAT(header, HasSubstr("from_json<PingRequest>(const Json::Value&"));
  EXPECT_THAT(header, HasSubstr("from_json<Pong>(std::string_view"));
  EXPECT_THAT(header, HasSubstr("to_json(const PingRequest&"));
  EXPECT_THAT(header, HasSubstr("to_json_string(const Pong&"));
  EXPECT_THAT(header, HasSubstr("} // namespace howling::demo"));

  const std::string& source =
      _context.files().at("services/proto/demo.jsonrpc.pb.cc");
  EXPECT_THAT(
      source, HasSubstr("#include \"services/proto/demo.jsonrpc.pb.h\""));
  EXPECT_THAT(source, HasSubstr("JsonStringToMessage"));
  EXPECT_THAT(source, HasSubstr("MessageToJsonString"));
  EXPECT_THAT(source, HasSubstr("ignore_unknown_fields = false"));
  EXPECT_THAT(source, HasSubstr("always_print_fields_with_no_presence = true"));
}

TEST_F(
    CodeGeneratorTest, GeneratesMinimalConverterFilesWhenProtoHasNoMessages) {
  const google::protobuf::FileDescriptor* file =
      build_file("enums_only.proto", "", {});

  std::string error;
  ASSERT_TRUE(_generator.Generate(file, "converter", &_context, &error))
      << error;

  const std::string& header = _context.files().at("enums_only.jsonrpc.pb.h");
  EXPECT_THAT(header, Not(HasSubstr("namespace ")));
  EXPECT_THAT(header, Not(HasSubstr("from_json")));

  const std::string& source = _context.files().at("enums_only.jsonrpc.pb.cc");
  EXPECT_THAT(source, Not(HasSubstr("make_parse_options")));
}

TEST_F(CodeGeneratorTest, GeneratesSchemaHeaderAndSourceWithComments) {
  const google::protobuf::FileDescriptor* file =
      parse_proto("services/proto/demo.proto", R"proto(
        syntax = "proto3";
        package howling.demo;

        message PingRequest {
          // Required. Target host name.
          string host_name = 1;
        }
      )proto");
  ASSERT_NE(file, nullptr);

  std::string error;
  ASSERT_TRUE(_generator.Generate(file, "schema", &_context, &error)) << error;
  ASSERT_TRUE(_context.files().contains("services/proto/demo.schema.pb.h"));
  ASSERT_TRUE(_context.files().contains("services/proto/demo.schema.pb.cc"));

  const std::string& header =
      _context.files().at("services/proto/demo.schema.pb.h");
  EXPECT_THAT(header, HasSubstr("#include \"services/proto/demo.pb.h\""));
  EXPECT_THAT(
      header, HasSubstr("HOWLING_CC_PROTO_JSONRPC_SCHEMA_NS_howling_demo"));
  EXPECT_THAT(header, HasSubstr("namespace howling::demo {"));
  EXPECT_THAT(header, HasSubstr("json_schema<PingRequest>()"));
  EXPECT_THAT(header, HasSubstr("} // namespace howling::demo"));

  const std::string& source =
      _context.files().at("services/proto/demo.schema.pb.cc");
  EXPECT_THAT(
      source, HasSubstr("#include \"services/proto/demo.schema.pb.h\""));
  EXPECT_THAT(source, HasSubstr("R\"jsonrpc("));
  EXPECT_THAT(source, HasSubstr("\"hostName\""));
  EXPECT_THAT(source, HasSubstr("\"required\":[\"hostName\"]"));
  EXPECT_THAT(source, HasSubstr("\"description\":\"Target host name.\""));
}

TEST_F(CodeGeneratorTest, AvoidsDelimiterCollisionInSchemaRawString) {
  const google::protobuf::FileDescriptor* file =
      parse_proto("collision.proto", R"proto(
        syntax = "proto3";
        package demo;

        message Tricky {
          // Ends with )jsonrpc
          string note = 1;
        }
      )proto");
  ASSERT_NE(file, nullptr);

  std::string error;
  ASSERT_TRUE(_generator.Generate(file, "schema", &_context, &error)) << error;
  const std::string& source = _context.files().at("collision.schema.pb.cc");
  EXPECT_THAT(source, HasSubstr("R\"jsonrpc_0("));
}

TEST_F(CodeGeneratorTest, GeneratesMinimalSchemaFilesWhenProtoHasNoMessages) {
  const google::protobuf::FileDescriptor* file =
      build_file("enums_only.proto", "", {});

  std::string error;
  ASSERT_TRUE(_generator.Generate(file, "schema", &_context, &error)) << error;

  const std::string& header = _context.files().at("enums_only.schema.pb.h");
  EXPECT_THAT(header, Not(HasSubstr("json_schema")));

  const std::string& source = _context.files().at("enums_only.schema.pb.cc");
  EXPECT_THAT(source, Not(HasSubstr("howling::to_json")));
}

} // namespace
} // namespace howling::cc_proto_jsonrpc
