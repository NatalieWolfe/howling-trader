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
  std::optional<time_point> market_opened_at;
  std::optional<time_point> market_closed_at;
  std::optional<time_point> pre_market_opened_at;
  std::optional<time_point> after_hours_closed_at;
  time_point updated_at;

  /**
   * @brief Returns true if the regular market session opened on this date.
   */
  [[nodiscard]] bool is_open() const { return market_opened_at.has_value(); }
};

} // namespace howling::storage
