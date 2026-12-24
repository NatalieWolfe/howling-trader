#include "services/reader_mcp/handlers/validation.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "services/mcp/tool_handler.h"
#include "strings/format.h"
#include "strings/parse.h"
#include "json/value.h"

namespace howling::reader_mcp {
namespace {

bool is_json_integer(const Json::Value& value) {
  return !value.isBool() && value.isIntegral() && value.isInt64();
}

std::chrono::system_clock::time_point
parse_timestamp_or_throw(std::string_view value) {
  try {
    return parse_iso8601(value);
  } catch (const std::logic_error& error) {
    throw mcp::tool_error(error.what());
  }
}

// Validates a strict YYYY-MM-DD calendar date string or throws mcp::tool_error.
std::string
validate_date_or_throw(std::string_view value, std::string_view field_name) {
  auto is_digit = [](char ch) {
    return std::isdigit(static_cast<unsigned char>(ch)) != 0;
  };
  const bool format_ok = value.size() == 10 && value[4] == '-' &&
      value[7] == '-' && is_digit(value[0]) && is_digit(value[1]) &&
      is_digit(value[2]) && is_digit(value[3]) && is_digit(value[5]) &&
      is_digit(value[6]) && is_digit(value[8]) && is_digit(value[9]);
  if (!format_ok) {
    throw mcp::tool_error(
        std::format(
            "Invalid {}: \"{}\". Expected YYYY-MM-DD date.",
            field_name,
            value));
  }
  const int year_value = std::stoi(std::string(value.substr(0, 4)));
  const unsigned month_value =
      static_cast<unsigned>(std::stoi(std::string(value.substr(5, 2))));
  const unsigned day_value =
      static_cast<unsigned>(std::stoi(std::string(value.substr(8, 2))));
  const std::chrono::year_month_day parsed_date{
      std::chrono::year{year_value},
      std::chrono::month{month_value},
      std::chrono::day{day_value}};
  if (!parsed_date.ok()) {
    throw mcp::tool_error(
        std::format(
            "Invalid {}: \"{}\". Expected a valid calendar date.",
            field_name,
            value));
  }
  return std::string(value);
}

} // namespace

void validate_allowed_arguments(
    const Json::Value& arguments,
    std::initializer_list<std::string_view> allowed_keys) {
  if (!arguments.isObject()) {
    throw mcp::tool_error("Tool arguments must be a JSON object.");
  }
  for (const std::string& key : arguments.getMemberNames()) {
    const bool is_allowed =
        std::find(allowed_keys.begin(), allowed_keys.end(), key) !=
        allowed_keys.end();
    if (!is_allowed) {
      throw mcp::tool_error(std::format("Unknown argument '{}'.", key));
    }
  }
}

stock::Symbol parse_symbol(std::string_view symbol_name) {
  howling::stock::Symbol parsed = howling::stock::SYMBOL_UNSPECIFIED;
  if (!howling::stock::Symbol_Parse(std::string(symbol_name), &parsed) ||
      parsed == howling::stock::SYMBOL_UNSPECIFIED) {
    throw mcp::tool_error(std::format("Unknown symbol: \"{}\".", symbol_name));
  }
  return parsed;
}

std::string format_symbol_name(stock::Symbol symbol) {
  if (howling::stock::Symbol_IsValid(symbol) &&
      symbol != howling::stock::SYMBOL_UNSPECIFIED) {
    return howling::stock::Symbol_Name(symbol);
  }
  return "UNKNOWN";
}

trading::Action parse_action(std::string_view action_name) {
  howling::trading::Action parsed = howling::trading::ACTION_UNSPECIFIED;
  if (!howling::trading::Action_Parse(std::string(action_name), &parsed) ||
      parsed == howling::trading::ACTION_UNSPECIFIED) {
    throw mcp::tool_error(
        std::format(
            "Unknown action: \"{}\". Expected one of: BUY, SELL, HOLD.",
            action_name));
  }
  return parsed;
}

std::string format_action_name(trading::Action action) {
  if (howling::trading::Action_IsValid(action) &&
      action != howling::trading::ACTION_UNSPECIFIED) {
    return howling::trading::Action_Name(action);
  }
  return "UNKNOWN";
}

std::string
get_required_string(const Json::Value& arguments, std::string_view field_name) {
  const std::string key(field_name);
  if (!arguments.isMember(key) || arguments[key].isNull()) {
    throw mcp::tool_error(std::format("Missing required argument '{}'.", key));
  }
  if (!arguments[key].isString()) {
    throw mcp::tool_error(std::format("Argument '{}' must be a string.", key));
  }
  return arguments[key].asString();
}

std::optional<std::string>
get_optional_string(const Json::Value& arguments, std::string_view field_name) {
  const std::string key(field_name);
  if (!arguments.isMember(key) || arguments[key].isNull()) {
    return std::nullopt;
  }
  if (!arguments[key].isString()) {
    throw mcp::tool_error(std::format("Argument '{}' must be a string.", key));
  }
  return arguments[key].asString();
}

std::optional<bool>
get_optional_bool(const Json::Value& arguments, std::string_view field_name) {
  const std::string key(field_name);
  if (!arguments.isMember(key) || arguments[key].isNull()) {
    return std::nullopt;
  }
  if (!arguments[key].isBool()) {
    throw mcp::tool_error(std::format("Argument '{}' must be a boolean.", key));
  }
  return arguments[key].asBool();
}

std::optional<int64_t> get_optional_positive_int64(
    const Json::Value& arguments, std::string_view field_name) {
  const std::string key(field_name);
  if (!arguments.isMember(key) || arguments[key].isNull()) {
    return std::nullopt;
  }
  if (!is_json_integer(arguments[key])) {
    throw mcp::tool_error(
        std::format("Argument '{}' must be an integer.", key));
  }
  const int64_t value = arguments[key].asInt64();
  if (value <= 0) {
    throw mcp::tool_error(
        std::format("Argument '{}' must be greater than zero.", key));
  }
  return value;
}

std::pair<int32_t, int32_t> get_pagination(const Json::Value& arguments) {
  int32_t limit = DEFAULT_LIMIT;
  int32_t offset = 0;

  if (arguments.isMember("limit") && !arguments["limit"].isNull()) {
    if (!is_json_integer(arguments["limit"])) {
      throw mcp::tool_error("Argument 'limit' must be an integer.");
    }
    const int64_t parsed_limit = arguments["limit"].asInt64();
    if (parsed_limit <= 0 || parsed_limit > MAX_LIMIT) {
      throw mcp::tool_error(
          std::format("Argument 'limit' must be between 1 and {}.", MAX_LIMIT));
    }
    limit = static_cast<int32_t>(parsed_limit);
  }

  if (arguments.isMember("offset") && !arguments["offset"].isNull()) {
    if (!is_json_integer(arguments["offset"])) {
      throw mcp::tool_error("Argument 'offset' must be an integer.");
    }
    const int64_t parsed_offset = arguments["offset"].asInt64();
    if (parsed_offset < 0 ||
        parsed_offset > std::numeric_limits<int32_t>::max()) {
      throw mcp::tool_error(
          "Argument 'offset' must be a non-negative 32-bit integer.");
    }
    offset = static_cast<int32_t>(parsed_offset);
  }

  return {limit, offset};
}

sort_order
parse_sort_order(const Json::Value& arguments, sort_order default_order) {
  const std::optional<std::string> order_text =
      get_optional_string(arguments, "order");
  if (!order_text.has_value()) return default_order;
  if (*order_text == "asc") return sort_order::ASCENDING;
  if (*order_text == "desc") return sort_order::DESCENDING;
  throw mcp::tool_error(
      std::format(
          "Invalid order: \"{}\". Expected 'asc' or 'desc'.", *order_text));
}

std::pair<
    std::optional<std::chrono::system_clock::time_point>,
    std::optional<std::chrono::system_clock::time_point>>
parse_time_range(const Json::Value& arguments) {
  std::optional<std::chrono::system_clock::time_point> start_time;
  std::optional<std::chrono::system_clock::time_point> end_time;
  if (const std::optional<std::string> start_time_text =
          get_optional_string(arguments, "start_time");
      start_time_text.has_value()) {
    start_time = parse_timestamp_or_throw(*start_time_text);
  }
  if (const std::optional<std::string> end_time_text =
          get_optional_string(arguments, "end_time");
      end_time_text.has_value()) {
    end_time = parse_timestamp_or_throw(*end_time_text);
  }
  if (start_time.has_value() && end_time.has_value() &&
      *start_time > *end_time) {
    throw mcp::tool_error("start_time must be less than or equal to end_time.");
  }
  return {start_time, end_time};
}

std::pair<std::optional<std::string>, std::optional<std::string>>
parse_date_range(const Json::Value& arguments) {
  std::optional<std::string> start_date;
  std::optional<std::string> end_date;
  if (const std::optional<std::string> start_text =
          get_optional_string(arguments, "start_date");
      start_text.has_value()) {
    start_date = validate_date_or_throw(*start_text, "start_date");
  }
  if (const std::optional<std::string> end_text =
          get_optional_string(arguments, "end_date");
      end_text.has_value()) {
    end_date = validate_date_or_throw(*end_text, "end_date");
  }
  if (start_date.has_value() && end_date.has_value() &&
      *start_date > *end_date) {
    throw mcp::tool_error("start_date must be less than or equal to end_date.");
  }
  return {std::move(start_date), std::move(end_date)};
}

Json::Value to_json_timestamp_or_null(
    std::optional<std::chrono::system_clock::time_point> timestamp) {
  if (!timestamp.has_value()) return Json::Value(Json::nullValue);
  return Json::Value(to_iso8601(*timestamp));
}

Json::Value to_json_double_or_null(std::optional<double> value) {
  if (!value.has_value()) return Json::Value(Json::nullValue);
  return Json::Value(*value);
}

void add_symbol_schema(Json::Value& properties, std::string_view description) {
  Json::Value symbol(Json::objectValue);
  symbol["type"] = "string";
  symbol["description"] = std::string(description);
  properties["symbol"] = std::move(symbol);
}

void add_dry_run_schema(Json::Value& properties) {
  Json::Value dry_run(Json::objectValue);
  dry_run["type"] = "boolean";
  dry_run["description"] = "Optional filter for dry-run vs. live trades.";
  properties["dry_run"] = std::move(dry_run);
}

void add_time_range_schema(
    Json::Value& properties,
    std::string_view start_time_suffix,
    std::string_view end_time_suffix) {
  std::string start_description =
      "Inclusive start timestamp in ISO-8601 format with a required timezone "
      "offset (Z or +/-HH:MM).";
  if (!start_time_suffix.empty()) {
    start_description.push_back(' ');
    start_description.append(start_time_suffix);
  }
  Json::Value start_time(Json::objectValue);
  start_time["type"] = "string";
  start_time["format"] = "date-time";
  start_time["description"] = std::move(start_description);
  properties["start_time"] = std::move(start_time);

  std::string end_description =
      "Inclusive end timestamp in ISO-8601 format with a required timezone "
      "offset (Z or +/-HH:MM).";
  if (!end_time_suffix.empty()) {
    end_description.push_back(' ');
    end_description.append(end_time_suffix);
  }
  Json::Value end_time(Json::objectValue);
  end_time["type"] = "string";
  end_time["format"] = "date-time";
  end_time["description"] = std::move(end_description);
  properties["end_time"] = std::move(end_time);
}

void add_date_range_schema(Json::Value& properties) {
  Json::Value start_date(Json::objectValue);
  start_date["type"] = "string";
  start_date["format"] = "date";
  start_date["description"] =
      "Inclusive start trading date in YYYY-MM-DD format (America/New_York).";
  properties["start_date"] = std::move(start_date);

  Json::Value end_date(Json::objectValue);
  end_date["type"] = "string";
  end_date["format"] = "date";
  end_date["description"] =
      "Inclusive end trading date in YYYY-MM-DD format (America/New_York).";
  properties["end_date"] = std::move(end_date);
}

void add_pagination_schema(Json::Value& properties) {
  Json::Value limit(Json::objectValue);
  limit["type"] = "integer";
  limit["minimum"] = 1;
  limit["maximum"] = MAX_LIMIT;
  limit["default"] = DEFAULT_LIMIT;
  limit["description"] =
      std::format("Maximum number of rows to return (1-{}).", MAX_LIMIT);
  properties["limit"] = std::move(limit);

  Json::Value offset(Json::objectValue);
  offset["type"] = "integer";
  offset["minimum"] = 0;
  offset["default"] = 0;
  offset["description"] = "Number of rows to skip for pagination.";
  properties["offset"] = std::move(offset);

  Json::Value order(Json::objectValue);
  order["type"] = "string";
  order["enum"] = Json::Value(Json::arrayValue);
  order["enum"].append("asc");
  order["enum"].append("desc");
  order["default"] = "desc";
  order["description"] = "Sort order by timestamp ('asc' or 'desc').";
  properties["order"] = std::move(order);
}

Json::Value make_tool_input_schema(
    Json::Value properties,
    std::initializer_list<std::string_view> required_keys) {
  Json::Value schema(Json::objectValue);
  schema["type"] = "object";
  schema["properties"] = std::move(properties);
  schema["additionalProperties"] = false;
  if (required_keys.size() > 0) {
    Json::Value required(Json::arrayValue);
    for (std::string_view key : required_keys) {
      required.append(std::string(key));
    }
    schema["required"] = std::move(required);
  }
  return schema;
}

} // namespace howling::reader_mcp
