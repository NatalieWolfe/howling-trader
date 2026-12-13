#include "tooling/cc_proto_jsonrpc/code_generator.h"

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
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

TEST_F(CodeGeneratorTest, SchemaModeThrowsLogicErrorWhenUnimplemented) {
  const google::protobuf::FileDescriptor* file =
      build_file("sample.proto", "sample", {"Ping"});
  std::string error;
  EXPECT_THROW(
      (void)_generator.Generate(file, "schema", &_context, &error),
      std::logic_error);
}

} // namespace
} // namespace howling::cc_proto_jsonrpc
