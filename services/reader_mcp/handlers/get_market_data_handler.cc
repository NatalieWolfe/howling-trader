#include "services/reader_mcp/handlers/get_market_data_handler.h"

#include <cstdint>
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

get_market_data_handler::get_market_data_handler(reader_db_pool& db_pool)
    : _db_pool(db_pool) {}

std::string_view get_market_data_handler::name() const {
  return "get_market_data";
}

std::string_view get_market_data_handler::description() const {
  return "Query Level-1 market quotes (bid, ask, last) for a stock symbol. "
         "Raw quotes are delta-encoded (0.0 means unchanged); set "
         "carry_forward=true to reconstruct active top-of-book values.";
}

Json::Value get_market_data_handler::input_schema() const {
  Json::Value properties(Json::objectValue);
  add_symbol_schema(
      properties,
      "Uppercase stock symbol enum name (e.g. NVDA, AAPL, AMD, MU, RIVN).");
  add_time_range_schema(properties);
  add_pagination_schema(properties);

  Json::Value carry_forward(Json::objectValue);
  carry_forward["type"] = "boolean";
  carry_forward["default"] = false;
  carry_forward["description"] =
      "When true, carries forward the latest non-zero bid, ask, last, and lot "
      "sizes across delta-encoded quote ticks (seeding from prior ticks before "
      "the window).";
  properties["carry_forward"] = std::move(carry_forward);

  return make_tool_input_schema(std::move(properties), {"symbol"});
}

mcp::tool_annotations get_market_data_handler::annotations() const {
  return mcp::tool_annotations{.read_only_hint = true};
}

mcp::tool_result get_market_data_handler::call(const Json::Value& arguments) {
  validate_allowed_arguments(
      arguments,
      {"symbol",
       "start_time",
       "end_time",
       "limit",
       "offset",
       "order",
       "carry_forward"});

  const std::string symbol_name = get_required_string(arguments, "symbol");

  market_query query;
  query.symbol = parse_symbol(symbol_name);
  std::tie(query.start_time, query.end_time) = parse_time_range(arguments);
  query.order = parse_sort_order(arguments);
  std::tie(query.limit, query.offset) = get_pagination(arguments);
  query.carry_forward =
      get_optional_bool(arguments, "carry_forward").value_or(false);

  const reader_db_pool::scoped_resource db = _db_pool.acquire();
  const market_page page = db->read_market_data(query);

  Json::Value quotes(Json::arrayValue);
  for (const market_row& row : page.rows) {
    Json::Value item(Json::objectValue);
    item["symbol"] = format_symbol_name(row.symbol);
    item["emitted_at"] = to_iso8601(row.emitted_at);
    item["bid"] = row.bid;
    item["bid_lots"] = Json::Int64{row.bid_lots};
    item["ask"] = row.ask;
    item["ask_lots"] = Json::Int64{row.ask_lots};
    item["last"] = row.last;
    item["last_lots"] = Json::Int64{row.last_lots};
    quotes.append(std::move(item));
  }

  Json::Value payload(Json::objectValue);
  payload["symbol"] = symbol_name;
  payload["quotes"] = std::move(quotes);
  payload["count"] = Json::Int64{static_cast<int64_t>(page.rows.size())};
  payload["limit"] = query.limit;
  payload["offset"] = query.offset;
  payload["has_more"] = page.has_more;
  payload["carry_forward"] = query.carry_forward;

  return mcp::tool_result::ok(to_string(payload));
}

} // namespace howling::reader_mcp
