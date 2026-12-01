#include "services/db/reader/sql_builder.h"

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace howling::reader_internal {
namespace {

std::string_view order_direction(sort_order order) {
  return order == sort_order::ASC ? "ASC" : "DESC";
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

void append_time_range_and_pagination(
    std::string& sql,
    query_builder& builder,
    std::string_view time_column,
    const std::optional<std::chrono::system_clock::time_point>& start_time,
    const std::optional<std::chrono::system_clock::time_point>& end_time,
    std::string_view group_by_clause,
    std::string_view order_column,
    sort_order order,
    int32_t limit,
    int32_t offset) {
  if (start_time) {
    sql += std::format(" AND {} >= {}", time_column, builder.bind(*start_time));
  }
  if (end_time) {
    sql += std::format(" AND {} <= {}", time_column, builder.bind(*end_time));
  }
  if (!group_by_clause.empty()) {
    sql += " ";
    sql += group_by_clause;
  }
  std::string limit_param = builder.bind(static_cast<int64_t>(limit) + 1);
  std::string offset_param = builder.bind(static_cast<int64_t>(offset));
  sql += std::format(
      " ORDER BY {} {} LIMIT {} OFFSET {}",
      order_column,
      order_direction(order),
      limit_param,
      offset_param);
}

} // namespace howling::reader_internal
