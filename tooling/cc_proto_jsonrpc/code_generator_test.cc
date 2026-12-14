#include "tooling/cc_proto_jsonrpc/code_generator.h"

#include <stdexcept>
#include <string>

#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "google/protobuf/io/zero_copy_stream.h"
#include "gtest/gtest.h"

namespace howling::cc_proto_jsonrpc {
namespace {

class noop_generator_context final :
    public google::protobuf::compiler::GeneratorContext {
public:
  google::protobuf::io::ZeroCopyOutputStream*
  Open(const std::string& /*filename*/) override {
    return nullptr;
  }
};

class CodeGeneratorTest : public ::testing::Test {
protected:
  void SetUp() override {
    google::protobuf::FileDescriptorProto file_proto;
    file_proto.set_name("sample.proto");
    file_proto.set_package("sample");
    file_proto.set_syntax("proto3");
    file_proto.add_message_type()->set_name("Ping");
    _file = _pool.BuildFile(file_proto);
    ASSERT_NE(_file, nullptr);
  }

  google::protobuf::DescriptorPool _pool;
  const google::protobuf::FileDescriptor* _file = nullptr;
  noop_generator_context _context;
  jsonrpc_code_generator _generator;
};

TEST_F(CodeGeneratorTest, SupportsProto3Optional) {
  EXPECT_NE(
      _generator.GetSupportedFeatures() &
          google::protobuf::compiler::CodeGenerator::FEATURE_PROTO3_OPTIONAL,
      0U);
}

TEST_F(CodeGeneratorTest, RejectsUnknownParameter) {
  std::string error;
  EXPECT_FALSE(_generator.Generate(_file, "invalid", &_context, &error));
  EXPECT_FALSE(error.empty());
}

TEST_F(CodeGeneratorTest, UnimplementedModesThrowLogicError) {
  std::string error;
  EXPECT_THROW(
      (void)_generator.Generate(_file, "converter", &_context, &error),
      std::logic_error);
  EXPECT_THROW(
      (void)_generator.Generate(_file, "schema", &_context, &error),
      std::logic_error);
}

} // namespace
} // namespace howling::cc_proto_jsonrpc
