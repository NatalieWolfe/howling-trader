#include "tooling/cc_proto_jsonrpc/schema_builder.h"

#include <stdexcept>

#include "google/protobuf/descriptor.h"
#include "google/protobuf/descriptor.pb.h"
#include "gtest/gtest.h"

namespace howling::cc_proto_jsonrpc {
namespace {

TEST(SchemaBuilderTest, ThrowsLogicErrorWhenUnimplemented) {
  google::protobuf::FileDescriptorProto file_proto;
  file_proto.set_name("sample.proto");
  file_proto.set_package("sample");
  file_proto.set_syntax("proto3");
  file_proto.add_message_type()->set_name("Empty");

  google::protobuf::DescriptorPool pool;
  const google::protobuf::FileDescriptor* file = pool.BuildFile(file_proto);
  ASSERT_NE(file, nullptr);

  const google::protobuf::Descriptor* message =
      file->FindMessageTypeByName("Empty");
  ASSERT_NE(message, nullptr);

  EXPECT_THROW((void)build_message_schema(*message), std::logic_error);
}

} // namespace
} // namespace howling::cc_proto_jsonrpc
