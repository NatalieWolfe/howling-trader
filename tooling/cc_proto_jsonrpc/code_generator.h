#pragma once

#include <cstdint>
#include <string>

#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/descriptor.h"

namespace howling::cc_proto_jsonrpc {

/**
 * @brief Protoc plugin generator for C++ ProtoJSON converters and schemas.
 *
 * Accepts a plugin parameter specifying the artifact mode (`"converter"` or
 * `"schema"`) and emits `<stem>.jsonrpc.pb.{h,cc}` or `<stem>.schema.pb.{h,cc}`
 * in the `.proto` file's package namespace.
 */
class jsonrpc_code_generator final :
    public google::protobuf::compiler::CodeGenerator {
public:
  /**
   * @brief Generates C++ converter or schema files for a single `.proto` file.
   *
   * @param file
   *  Compiled protobuf file descriptor (including `SourceCodeInfo` when invoked
   *  by `protoc`).
   * @param parameter
   *  Codegen mode string: `"converter"` or `"schema"`.
   * @param generator_context
   *  Output stream factory provided by `protoc`.
   * @param error
   *  Populated with a diagnostic message when generation fails.
   *
   * @return `true` on success, `false` on error.
   */
  bool Generate(
      const google::protobuf::FileDescriptor* file,
      const std::string& parameter,
      google::protobuf::compiler::GeneratorContext* generator_context,
      std::string* error) const override;

  /**
   * @brief Declares supported protobuf compiler features (proto3 `optional`).
   */
  [[nodiscard]] std::uint64_t GetSupportedFeatures() const override;

private:
  bool _generate_converter(
      const google::protobuf::FileDescriptor& file,
      google::protobuf::compiler::GeneratorContext& generator_context,
      std::string* error) const;

  bool _generate_schema(
      const google::protobuf::FileDescriptor& file,
      google::protobuf::compiler::GeneratorContext& generator_context,
      std::string* error) const;
};

} // namespace howling::cc_proto_jsonrpc
