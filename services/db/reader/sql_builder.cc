#include "services/db/reader/sql_builder.h"

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace howling::reader_internal {
namespace {

std::string_view order_direction(sort_order order) {
  return order == sort_order::ASCENDING ? "ASC" : "DESC";
}

} // namespace

void validate_pagination(int32_t limit, int32_t offset) {
  if (limit <= 0) {
    throw std::invalid_argument("Query limit must be greater than zero.");
  }
  if (offset < 0) {
    throw std::invalid_argument("Query offset must be non-negative.");
  }
}

query_builder::query_builder(std::string_view initial_sql)
    : _sql{initial_sql} {}

query_builder& query_builder::append(std::string_view sql_fragment) {
  _sql.append(sql_fragment);
  return *this;
}

query_builder& query_builder::append_time_range(
    std::string_view time_column,
    std::optional<std::chrono::system_clock::time_point> start_time,
    std::optional<std::chrono::system_clock::time_point> end_time) {
  if (start_time && end_time) {
    bind(*start_time);
    const int start_param = _params.count();
    bind(*end_time);
    const int end_param = _params.count();
    _sql += std::format(
        " AND {} BETWEEN ${} AND ${}", time_column, start_param, end_param);
  } else if (start_time) {
    bind(*start_time);
    _sql += std::format(" AND {} >= ${}", time_column, _params.count());
  } else if (end_time) {
    bind(*end_time);
    _sql += std::format(" AND {} <= ${}", time_column, _params.count());
  }
  return *this;
}

query_builder& query_builder::append_group_by(std::string_view columns) {
  if (columns.empty()) {
    throw std::invalid_argument("GROUP BY columns must not be empty.");
  }
  _sql += std::format(" GROUP BY {}", columns);
  return *this;
}

query_builder&
query_builder::append_order_by(std::string_view column, sort_order order) {
  if (column.empty()) {
    throw std::invalid_argument("ORDER BY column must not be empty.");
  }
  _sql += std::format(" ORDER BY {} {}", column, order_direction(order));
  return *this;
}

query_builder& query_builder::append_pagination(int32_t limit, int32_t offset) {
  validate_pagination(limit, offset);
  bind(static_cast<int64_t>(limit) + 1);
  const int limit_param = _params.count();
  bind(static_cast<int64_t>(offset));
  const int offset_param = _params.count();
  _sql += std::format(" LIMIT ${} OFFSET ${}", limit_param, offset_param);
  return *this;
}

built_query query_builder::finish() {
  return built_query{
      .sql = std::move(_sql),
      .params = std::move(_params),
  };
}

} // namespace howling::reader_internal
