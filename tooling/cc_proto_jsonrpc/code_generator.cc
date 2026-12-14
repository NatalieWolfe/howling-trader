#include "tooling/cc_proto_jsonrpc/code_generator.h"

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>

#include "google/protobuf/compiler/code_generator.h"
#include "google/protobuf/descriptor.h"

namespace howling::cc_proto_jsonrpc {

bool jsonrpc_code_generator::Generate(
    const google::protobuf::FileDescriptor* file,
    const std::string& parameter,
    google::protobuf::compiler::GeneratorContext* generator_context,
    std::string* error) const {
  if (file == nullptr || generator_context == nullptr) {
    if (error != nullptr) *error = "File descriptor and context are required.";
    return false;
  }

  if (parameter == "converter") {
    return _generate_converter(*file, *generator_context, error);
  }
  if (parameter == "schema") {
    return _generate_schema(*file, *generator_context, error);
  }

  if (error != nullptr) {
    *error = std::format(
        "Unknown parameter '{}'; expected 'converter' or 'schema'.", parameter);
  }
  return false;
}

std::uint64_t jsonrpc_code_generator::GetSupportedFeatures() const {
  return FEATURE_PROTO3_OPTIONAL;
}

bool jsonrpc_code_generator::_generate_converter(
    const google::protobuf::FileDescriptor& /*file*/,
    google::protobuf::compiler::GeneratorContext& /*generator_context*/,
    std::string* /*error*/) const {
  throw std::logic_error("Converter code generation is not implemented.");
}

bool jsonrpc_code_generator::_generate_schema(
    const google::protobuf::FileDescriptor& /*file*/,
    google::protobuf::compiler::GeneratorContext& /*generator_context*/,
    std::string* /*error*/) const {
  throw std::logic_error("Schema code generation is not implemented.");
}

} // namespace howling::cc_proto_jsonrpc
