#include "tooling/cc_proto_jsonrpc/schema_builder.h"

#include <stdexcept>

#include "google/protobuf/descriptor.h"
#include "json/value.h"

namespace howling::cc_proto_jsonrpc {

Json::Value
build_message_schema(const google::protobuf::Descriptor& /*descriptor*/) {
  throw std::logic_error("build_message_schema() is not implemented.");
}

} // namespace howling::cc_proto_jsonrpc
