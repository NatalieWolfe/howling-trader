#include "tooling/cc_proto_jsonrpc/schema_builder.h"

#include <format>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "google/protobuf/descriptor.h"
#include "json/value.h"

namespace howling::cc_proto_jsonrpc {
namespace {

struct extracted_comment {
  std::string description;
  bool is_required = false;
};

std::string_view trim_view(std::string_view input) {
  constexpr std::string_view WHITESPACE = " \t\r\n";
  const std::size_t start = input.find_first_not_of(WHITESPACE);
  if (start == std::string_view::npos) return {};
  const std::size_t end = input.find_last_not_of(WHITESPACE);
  return input.substr(start, end - start + 1);
}

extracted_comment extract_comment(const google::protobuf::SourceLocation& loc) {
  std::string_view raw = loc.leading_comments;
  if (trim_view(raw).empty()) raw = loc.trailing_comments;

  extracted_comment result;
  std::size_t pos = 0;
  bool saw_first_line = false;
  while (pos <= raw.size()) {
    const std::size_t newline = raw.find('\n', pos);
    const std::string_view line = trim_view(
        newline == std::string_view::npos ? raw.substr(pos)
                                          : raw.substr(pos, newline - pos));
    if (!line.empty()) {
      if (!saw_first_line) {
        saw_first_line = true;
        result.is_required = line.starts_with("Required.");
      }
      if (!result.description.empty()) result.description.push_back(' ');
      result.description.append(line);
    }
    if (newline == std::string_view::npos) break;
    pos = newline + 1;
  }
  return result;
}

template <typename DescriptorT>
extracted_comment get_comment(const DescriptorT& descriptor) {
  google::protobuf::SourceLocation location;
  if (!descriptor.GetSourceLocation(&location)) return {};
  return extract_comment(location);
}

bool is_unspecified_zero_enum(
    const google::protobuf::EnumValueDescriptor& value) {
  return value.number() == 0 &&
      std::string_view(value.name()).ends_with("_UNSPECIFIED");
}

Json::Value build_enum_schema(const google::protobuf::EnumDescriptor& desc) {
  Json::Value values(Json::arrayValue);
  for (int i = 0; i < desc.value_count(); ++i) {
    const google::protobuf::EnumValueDescriptor* value = desc.value(i);
    if (!is_unspecified_zero_enum(*value)) {
      values.append(std::string(value->name()));
    }
  }
  Json::Value schema(Json::objectValue);
  schema["type"] = "string";
  schema["enum"] = std::move(values);
  return schema;
}

Json::Value build_oneof_constraint(
    const google::protobuf::OneofDescriptor& oneof, bool is_required) {
  Json::Value branches(Json::arrayValue);
  for (int i = 0; i < oneof.field_count(); ++i) {
    Json::Value branch(Json::objectValue);
    Json::Value required(Json::arrayValue);
    required.append(std::string(oneof.field(i)->json_name()));
    branch["required"] = std::move(required);

    if (oneof.field_count() > 1) {
      Json::Value forbidden(Json::arrayValue);
      for (int j = 0; j < oneof.field_count(); ++j) {
        if (i == j) continue;
        Json::Value other(Json::objectValue);
        Json::Value other_required(Json::arrayValue);
        other_required.append(std::string(oneof.field(j)->json_name()));
        other["required"] = std::move(other_required);
        forbidden.append(std::move(other));
      }
      Json::Value not_clause(Json::objectValue);
      not_clause["anyOf"] = std::move(forbidden);
      branch["not"] = std::move(not_clause);
    }
    branches.append(std::move(branch));
  }

  if (!is_required) {
    Json::Value none_set(Json::arrayValue);
    for (int i = 0; i < oneof.field_count(); ++i) {
      Json::Value req(Json::objectValue);
      Json::Value req_fields(Json::arrayValue);
      req_fields.append(std::string(oneof.field(i)->json_name()));
      req["required"] = std::move(req_fields);
      none_set.append(std::move(req));
    }
    Json::Value none_branch(Json::objectValue);
    none_branch["not"]["anyOf"] = std::move(none_set);
    branches.append(std::move(none_branch));
  }
  return branches;
}

class schema_context {
public:
  [[nodiscard]] Json::Value
  build_root(const google::protobuf::Descriptor& descriptor) {
    Json::Value root = _build_message(descriptor, /*is_root=*/true);
    if (!_defs.empty()) {
      Json::Value defs(Json::objectValue);
      for (const auto& [name, schema] : _defs) { defs[name] = schema; }
      root["$defs"] = std::move(defs);
    }
    return root;
  }

private:
  Json::Value
  _build_message(const google::protobuf::Descriptor& descriptor, bool is_root) {
    const std::string full_name(descriptor.full_name());
    if (full_name == "google.protobuf.Timestamp") {
      Json::Value schema(Json::objectValue);
      schema["type"] = "string";
      schema["format"] = "date-time";
      return schema;
    }
    if (full_name == "google.protobuf.Duration") {
      Json::Value schema(Json::objectValue);
      schema["type"] = "string";
      return schema;
    }

    if (_active_messages.contains(full_name) || _defs.contains(full_name)) {
      _recursive_messages.insert(full_name);
      Json::Value ref(Json::objectValue);
      ref["$ref"] = std::format("#/$defs/{}", full_name);
      return ref;
    }

    _active_messages.insert(full_name);

    Json::Value properties(Json::objectValue);
    Json::Value required(Json::arrayValue);
    for (int i = 0; i < descriptor.field_count(); ++i) {
      const google::protobuf::FieldDescriptor* field = descriptor.field(i);
      const extracted_comment comment = get_comment(*field);
      Json::Value field_schema = _build_field(*field);
      if (!comment.description.empty()) {
        field_schema["description"] = comment.description;
      }
      const std::string json_name(field->json_name());
      properties[json_name] = std::move(field_schema);
      if (comment.is_required) required.append(json_name);
    }

    Json::Value schema(Json::objectValue);
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    if (!required.empty()) schema["required"] = std::move(required);

    const extracted_comment msg_comment = get_comment(descriptor);
    if (!msg_comment.description.empty()) {
      schema["description"] = msg_comment.description;
    }

    std::vector<const google::protobuf::OneofDescriptor*> real_oneofs;
    for (int i = 0; i < descriptor.real_oneof_decl_count(); ++i) {
      real_oneofs.push_back(descriptor.real_oneof_decl(i));
    }
    if (real_oneofs.size() == 1 &&
        real_oneofs[0]->field_count() == descriptor.field_count()) {
      schema["minProperties"] = 1;
      schema["maxProperties"] = 1;
    } else if (real_oneofs.size() == 1) {
      const extracted_comment oneof_comment = get_comment(*real_oneofs[0]);
      schema["oneOf"] =
          build_oneof_constraint(*real_oneofs[0], oneof_comment.is_required);
    } else if (real_oneofs.size() > 1) {
      Json::Value all_of(Json::arrayValue);
      for (const google::protobuf::OneofDescriptor* oneof : real_oneofs) {
        const extracted_comment oneof_comment = get_comment(*oneof);
        Json::Value entry(Json::objectValue);
        entry["oneOf"] =
            build_oneof_constraint(*oneof, oneof_comment.is_required);
        all_of.append(std::move(entry));
      }
      schema["allOf"] = std::move(all_of);
    }

    _active_messages.erase(full_name);

    if (_recursive_messages.contains(full_name)) {
      _defs[full_name] = schema;
      if (!is_root) {
        Json::Value ref(Json::objectValue);
        ref["$ref"] = std::format("#/$defs/{}", full_name);
        return ref;
      }
    }
    return schema;
  }

  Json::Value _build_field(const google::protobuf::FieldDescriptor& field) {
    if (field.is_map()) {
      Json::Value schema(Json::objectValue);
      schema["type"] = "object";
      schema["additionalProperties"] =
          _build_singular_field(*field.message_type()->map_value());
      return schema;
    }
    if (field.is_repeated()) {
      Json::Value schema(Json::objectValue);
      schema["type"] = "array";
      schema["items"] = _build_singular_field(field);
      return schema;
    }
    return _build_singular_field(field);
  }

  Json::Value
  _build_singular_field(const google::protobuf::FieldDescriptor& field) {
    Json::Value schema(Json::objectValue);
    switch (field.type()) {
      case google::protobuf::FieldDescriptor::TYPE_BOOL:
        schema["type"] = "boolean";
        return schema;
      case google::protobuf::FieldDescriptor::TYPE_INT32:
      case google::protobuf::FieldDescriptor::TYPE_SINT32:
      case google::protobuf::FieldDescriptor::TYPE_SFIXED32:
      case google::protobuf::FieldDescriptor::TYPE_UINT32:
      case google::protobuf::FieldDescriptor::TYPE_FIXED32:
        schema["type"] = "integer";
        return schema;
      case google::protobuf::FieldDescriptor::TYPE_INT64:
      case google::protobuf::FieldDescriptor::TYPE_SINT64:
      case google::protobuf::FieldDescriptor::TYPE_SFIXED64:
      case google::protobuf::FieldDescriptor::TYPE_UINT64:
      case google::protobuf::FieldDescriptor::TYPE_FIXED64: {
        Json::Value types(Json::arrayValue);
        types.append("string");
        types.append("integer");
        schema["type"] = std::move(types);
        return schema;
      }
      case google::protobuf::FieldDescriptor::TYPE_FLOAT:
      case google::protobuf::FieldDescriptor::TYPE_DOUBLE:
        schema["type"] = "number";
        return schema;
      case google::protobuf::FieldDescriptor::TYPE_STRING:
      case google::protobuf::FieldDescriptor::TYPE_BYTES:
        schema["type"] = "string";
        return schema;
      case google::protobuf::FieldDescriptor::TYPE_ENUM:
        return build_enum_schema(*field.enum_type());
      case google::protobuf::FieldDescriptor::TYPE_MESSAGE:
      case google::protobuf::FieldDescriptor::TYPE_GROUP:
        return _build_message(*field.message_type(), /*is_root=*/false);
    }
    return schema;
  }

  std::unordered_set<std::string> _active_messages;
  std::set<std::string> _recursive_messages;
  std::map<std::string, Json::Value> _defs;
};

} // namespace

Json::Value
build_message_schema(const google::protobuf::Descriptor& descriptor) {
  schema_context context;
  return context.build_root(descriptor);
}

} // namespace howling::cc_proto_jsonrpc
