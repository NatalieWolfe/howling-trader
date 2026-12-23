#include "howling_tools/market_calendar.h"

#include <chrono>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>

#include "api/schwab.h"
#include "time/market_time.h"

namespace howling {
namespace {

constexpr std::chrono::hours POST_MARKET_COLLECTION_DURATION{1};

} // namespace

std::string current_market_date(std::chrono::system_clock::time_point now) {
  const std::chrono::year_month_day trading_date{market_trading_day(now)};
  return std::format(
      "{:04d}-{:02d}-{:02d}",
      static_cast<int>(trading_date.year()),
      static_cast<unsigned>(trading_date.month()),
      static_cast<unsigned>(trading_date.day()));
}

std::optional<std::chrono::system_clock::time_point>
resolve_shutdown_deadline(const schwab::market_hours& hours) {
  if (!hours.is_open()) return std::nullopt;
  if (!hours.market_closed_at.has_value()) {
    throw std::runtime_error(
        std::format(
            "Market hours for {} indicate market is open, but market_closed_at "
            "is missing.",
            hours.market_date));
  }
  return *hours.market_closed_at + POST_MARKET_COLLECTION_DURATION;
}

} // namespace howling
