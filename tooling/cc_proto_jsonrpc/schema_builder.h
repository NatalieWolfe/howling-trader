#pragma once

#include "google/protobuf/descriptor.h"
#include "json/value.h"

namespace howling::cc_proto_jsonrpc {

/**
 * @brief Builds a JSON Schema object describing a protobuf message type.
 *
 * Inspects the message's protobuf descriptor and `SourceCodeInfo` comments to
 * produce a ProtoJSON-compatible JSON Schema with self-contained sub-schemas
 * and `$defs`/`$ref` entries for recursive types.
 *
 * @param descriptor Protobuf descriptor for the root message.
 *
 * @return A `Json::Value` object representing the JSON Schema.
 */
[[nodiscard]] Json::Value
build_message_schema(const google::protobuf::Descriptor& descriptor);

} // namespace howling::cc_proto_jsonrpc
