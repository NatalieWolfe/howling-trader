#include "services/reader_mcp/handlers/get_market_hours_handler.h"

#include <cstdint>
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

get_market_hours_handler::get_market_hours_handler(reader_db_pool& db_pool)
    : _db_pool(db_pool) {}

std::string_view get_market_hours_handler::name() const {
  return "get_market_hours";
}

std::string_view get_market_hours_handler::description() const {
  return "Query equity market session hours (regular open/close, pre-market, "
         "after-hours, and holiday closures) by trading date.";
}

Json::Value get_market_hours_handler::input_schema() const {
  Json::Value properties(Json::objectValue);
  add_date_range_schema(properties);
  add_pagination_schema(properties);
  properties["order"]["description"] =
      "Sort order by market_date ('asc' or 'desc').";

  return make_tool_input_schema(std::move(properties));
}

mcp::tool_annotations get_market_hours_handler::annotations() const {
  return mcp::tool_annotations{.read_only_hint = true};
}

mcp::tool_result get_market_hours_handler::call(const Json::Value& arguments) {
  validate_allowed_arguments(
      arguments, {"start_date", "end_date", "limit", "offset", "order"});

  market_hours_query query;
  std::tie(query.start_date, query.end_date) = parse_date_range(arguments);
  query.order = parse_sort_order(arguments);
  std::tie(query.limit, query.offset) = get_pagination(arguments);

  const reader_db_pool::scoped_resource db = _db_pool.acquire();
  const market_hours_page page = db->read_market_hours(query);

  Json::Value market_hours(Json::arrayValue);
  for (const market_hours_row& row : page.rows) {
    Json::Value item(Json::objectValue);
    item["market_date"] = row.market_date;
    item["is_open"] = row.market_opened_at.has_value();
    item["market_opened_at"] = to_json_timestamp_or_null(row.market_opened_at);
    item["market_closed_at"] = to_json_timestamp_or_null(row.market_closed_at);
    item["pre_market_opened_at"] =
        to_json_timestamp_or_null(row.pre_market_opened_at);
    item["after_hours_closed_at"] =
        to_json_timestamp_or_null(row.after_hours_closed_at);
    item["updated_at"] = to_iso8601(row.updated_at);
    market_hours.append(std::move(item));
  }

  Json::Value payload(Json::objectValue);
  payload["market_hours"] = std::move(market_hours);
  payload["count"] = Json::Int64{static_cast<int64_t>(page.rows.size())};
  payload["limit"] = query.limit;
  payload["offset"] = query.offset;
  payload["has_more"] = page.has_more;

  return mcp::tool_result::ok(to_string(payload));
}

} // namespace howling::reader_mcp
