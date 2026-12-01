#include "services/reader_mcp/handlers/get_candles_handler.h"

#include <chrono>
#include <cstdint>
#include <format>
#include <limits>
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

static_assert(
    MAX_BUCKET_SECONDS <= std::numeric_limits<int64_t>::max() / 1'000'000,
    "MAX_BUCKET_SECONDS must not overflow microsecond conversion.");

get_candles_handler::get_candles_handler(reader_db_pool& db_pool)
    : _db_pool(db_pool) {}

std::string_view get_candles_handler::name() const {
  return "get_candles";
}

std::string_view get_candles_handler::description() const {
  return "Query raw or time-bucketed OHLCV candles for a stock symbol.";
}

Json::Value get_candles_handler::input_schema() const {
  Json::Value properties(Json::objectValue);
  add_symbol_schema(
      properties,
      "Uppercase stock symbol enum name (e.g. NVDA, AAPL, AMD, MU, RIVN).");
  add_time_range_schema(properties);
  add_pagination_schema(properties);

  Json::Value bucket_seconds(Json::objectValue);
  bucket_seconds["type"] = "integer";
  bucket_seconds["minimum"] = 1;
  bucket_seconds["maximum"] = Json::Int64{MAX_BUCKET_SECONDS};
  bucket_seconds["description"] = std::format(
      "Optional bucket width in seconds for server-side OHLCV aggregation "
      "(1-{}).",
      MAX_BUCKET_SECONDS);
  properties["bucket_seconds"] = std::move(bucket_seconds);

  return make_tool_input_schema(std::move(properties), {"symbol"});
}

mcp::tool_annotations get_candles_handler::annotations() const {
  return mcp::tool_annotations{.read_only_hint = true};
}

mcp::tool_result get_candles_handler::call(const Json::Value& arguments) {
  validate_allowed_arguments(
      arguments,
      {"symbol",
       "start_time",
       "end_time",
       "limit",
       "offset",
       "order",
       "bucket_seconds"});

  const std::string symbol_name = get_required_string(arguments, "symbol");

  candle_query query;
  query.symbol = parse_symbol(symbol_name);
  std::tie(query.start_time, query.end_time) = parse_time_range(arguments);
  query.order = parse_sort_order(arguments);
  std::tie(query.limit, query.offset) = get_pagination(arguments);
  if (const std::optional<int64_t> bucket_seconds =
          get_optional_positive_int64(arguments, "bucket_seconds");
      bucket_seconds.has_value()) {
    if (*bucket_seconds > MAX_BUCKET_SECONDS) {
      throw mcp::tool_error(
          std::format(
              "Argument 'bucket_seconds' must be at most {}.",
              MAX_BUCKET_SECONDS));
    }
    query.bucket_duration = std::chrono::seconds{*bucket_seconds};
  }

  const reader_db_pool::scoped_resource db = _db_pool.acquire();
  const candle_page page = db->read_candles(query);

  Json::Value candles(Json::arrayValue);
  for (const candle_row& row : page.rows) {
    Json::Value item(Json::objectValue);
    item["symbol"] = format_symbol_name(row.symbol);
    item["opened_at"] = to_iso8601(row.opened_at);
    item["open"] = row.open;
    item["close"] = row.close;
    item["high"] = row.high;
    item["low"] = row.low;
    item["volume"] = Json::Int64{row.volume};
    item["duration_us"] = Json::Int64{row.duration.count()};
    candles.append(std::move(item));
  }

  Json::Value payload(Json::objectValue);
  payload["symbol"] = symbol_name;
  if (query.bucket_duration.has_value()) {
    payload["bucket_seconds"] = Json::Int64{query.bucket_duration->count()};
  }
  payload["candles"] = std::move(candles);
  payload["count"] = Json::Int64{static_cast<int64_t>(page.rows.size())};
  payload["limit"] = query.limit;
  payload["offset"] = query.offset;
  payload["has_more"] = page.has_more;

  return mcp::tool_result::ok(to_string(payload));
}

} // namespace howling::reader_mcp
