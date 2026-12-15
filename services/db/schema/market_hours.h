#pragma once

#include <chrono>
#include <optional>
#include <string>

namespace howling::storage {

/**
 * @brief Equity market session hours for a single trading date.
 */
struct market_hours {
  using time_point = std::chrono::system_clock::time_point;

  std::string market_date; // YYYY-MM-DD (America/New_York).
  bool is_open = false;
  std::optional<time_point> regular_open;
  std::optional<time_point> regular_close;
  std::optional<time_point> pre_open;
  std::optional<time_point> post_close;
  time_point updated_at;
};

} // namespace howling::storage
