#pragma once

#include <chrono>
#include <optional>
#include <string>

#include "services/db/schema/market_hours.h"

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
current_market_date_et(std::chrono::system_clock::time_point now);

/**
 * @brief Resolves the session shutdown deadline from equity market hours.
 *
 * Returns `std::nullopt` when the market is closed (`!hours.is_open()`). When
 * open, returns 15 minutes before `hours.market_closed_at` (for example,
 * `15:45` ET on a standard `16:00` ET close, or `12:45` ET on a `13:00` ET
 * early-close half-day).
 *
 * @param hours Equity market hours record for the trading day.
 *
 * @throws std::runtime_error If `hours.is_open()` is true but
 * `hours.market_closed_at` is missing.
 *
 * @return UTC shutdown deadline, or `std::nullopt` if the market is closed.
 */
[[nodiscard]] std::optional<std::chrono::system_clock::time_point>
resolve_shutdown_deadline(const storage::market_hours& hours);

} // namespace howling
