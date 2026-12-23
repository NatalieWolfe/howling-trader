#pragma once

#include <chrono>
#include <optional>
#include <string>

#include "api/schwab.h"

namespace howling {

/**
 * @brief Formats the US equity market trading date for @p now in
 * `America/New_York` as `YYYY-MM-DD`.
 *
 * @param now UTC timestamp to convert to the Eastern trading date.
 *
 * @return Market calendar date string formatted as `YYYY-MM-DD`.
 */
[[nodiscard]] std::string
current_market_date(std::chrono::system_clock::time_point now);

/**
 * @brief Resolves the session shutdown deadline from equity market hours.
 *
 * Returns `std::nullopt` when the market is closed (`!hours.is_open()`). When
 * open, returns 1 hour after `hours.market_closed_at` (for example, `17:00` ET
 * on a standard `16:00` ET close, or `14:00` ET on a `13:00` ET early-close
 * half-day) so the executor continues collecting post-market history after
 * trading ends.
 *
 * @param hours Equity market hours record for the trading day.
 *
 * @throws std::runtime_error If `hours.is_open()` is true but
 * `hours.market_closed_at` is missing.
 *
 * @return UTC shutdown deadline, or `std::nullopt` if the market is closed.
 */
[[nodiscard]] std::optional<std::chrono::system_clock::time_point>
resolve_shutdown_deadline(const schwab::market_hours& hours);

} // namespace howling
