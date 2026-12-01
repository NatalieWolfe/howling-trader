#include "services/mcp/tool_handler.h"

#include "json/value.h"

namespace howling::mcp {

Json::Value tool_annotations::to_json() const {
  Json::Value json(Json::objectValue);
  if (read_only_hint) json["readOnlyHint"] = *read_only_hint;
  if (destructive_hint) json["destructiveHint"] = *destructive_hint;
  if (idempotent_hint) json["idempotentHint"] = *idempotent_hint;
  if (open_world_hint) json["openWorldHint"] = *open_world_hint;
  return json;
}

} // namespace howling::mcp
