#include "services/reader_mcp/handlers/get_trades_handler.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "services/db/reader/reader_db.h"
#include "services/mcp/tool_handler.h"
#include "services/reader_mcp/handlers/validation.h"
#include "strings/format.h"
#include "strings/json.h"
#include "json/value.h"

namespace howling::reader_mcp {

get_trades_handler::get_trades_handler(reader_db_pool& db_pool)
    : _db_pool(db_pool) {}

std::string_view get_trades_handler::name() const {
  return "get_trades";
}

std::string_view get_trades_handler::description() const {
  return "Query executed trade records with optional symbol, action, dry_run, "
         "and time range filters.";
}

Json::Value get_trades_handler::input_schema() const {
  Json::Value properties(Json::objectValue);
  add_symbol_schema(
      properties, "Optional uppercase stock symbol enum filter (e.g. NVDA).");

  Json::Value action(Json::objectValue);
  action["type"] = "string";
  action["enum"] = Json::Value(Json::arrayValue);
  action["enum"].append("BUY");
  action["enum"].append("SELL");
  action["enum"].append("HOLD");
  action["description"] = "Optional uppercase trade action filter.";
  properties["action"] = std::move(action);

  add_dry_run_schema(properties);
  add_time_range_schema(properties);
  add_pagination_schema(properties);

  return make_tool_input_schema(std::move(properties));
}

mcp::tool_annotations get_trades_handler::annotations() const {
  return mcp::tool_annotations{.read_only_hint = true};
}

mcp::tool_result get_trades_handler::call(const Json::Value& arguments) {
  validate_allowed_arguments(
      arguments,
      {"symbol",
       "action",
       "dry_run",
       "start_time",
       "end_time",
       "limit",
       "offset",
       "order"});

  trade_query query;
  if (const std::optional<std::string> symbol_name =
          get_optional_string(arguments, "symbol");
      symbol_name.has_value()) {
    query.symbol = parse_symbol(*symbol_name);
  }
  if (const std::optional<std::string> action_name =
          get_optional_string(arguments, "action");
      action_name.has_value()) {
    query.action = parse_action(*action_name);
  }
  query.dry_run = get_optional_bool(arguments, "dry_run");
  std::tie(query.start_time, query.end_time) = parse_time_range(arguments);
  query.order = parse_sort_order(arguments);
  std::tie(query.limit, query.offset) = get_pagination(arguments);

  const reader_db_pool::scoped_resource db = _db_pool.acquire();
  const trade_page page = db->read_trades(query);

  Json::Value trades(Json::arrayValue);
  for (const trade_row& row : page.rows) {
    Json::Value item(Json::objectValue);
    item["executed_at"] = to_iso8601(row.executed_at);
    item["symbol"] = format_symbol_name(row.symbol);
    item["action"] = format_action_name(row.action);
    item["price"] = row.price;
    item["quantity"] = Json::Int64{row.quantity};
    item["confidence"] = row.confidence;
    item["dry_run"] = row.dry_run;
    trades.append(std::move(item));
  }

  Json::Value payload(Json::objectValue);
  payload["trades"] = std::move(trades);
  payload["count"] = Json::Int64{static_cast<int64_t>(page.rows.size())};
  payload["limit"] = query.limit;
  payload["offset"] = query.offset;
  payload["has_more"] = page.has_more;

  return mcp::tool_result::ok(to_string(payload));
}

} // namespace howling::reader_mcp
