#include "howling_tools/market_calendar.h"

#include <chrono>
#include <optional>
#include <stdexcept>

#include "services/db/schema/market_hours.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::seconds;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::std::chrono::year;

system_clock::time_point make_utc(
    int year_value,
    unsigned month_value,
    unsigned day_value,
    int hour_value,
    int minute_value,
    int second_value = 0) {
  return sys_days{year{year_value} / month{month_value} / day{day_value}} +
      hours{hour_value} + minutes{minute_value} + seconds{second_value};
}

TEST(MarketCalendarTest, CurrentMarketDateEtFormatsEstDateAndRollover) {
  // 2026-11-21 04:59:59 UTC is 2026-11-20 23:59:59 EST.
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 21, 4, 59, 59)), "2026-11-20");
  // 2026-11-21 05:00:00 UTC is 2026-11-21 00:00:00 EST.
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 21, 5, 0, 0)), "2026-11-21");
}

TEST(MarketCalendarTest, CurrentMarketDateEtFormatsEdtDateAndRollover) {
  // 2026-07-16 03:59:59 UTC is 2026-07-15 23:59:59 EDT.
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 7, 16, 3, 59, 59)), "2026-07-15");
  // 2026-07-16 04:00:00 UTC is 2026-07-16 00:00:00 EDT.
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 7, 16, 4, 0, 0)), "2026-07-16");
}

TEST(MarketCalendarTest, CurrentMarketDateEtHandlesDstTransitions) {
  // 2026-03-08 is US DST spring forward (EST -> EDT at 02:00 local / 07:00
  // UTC).
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 3, 8, 4, 59, 59)), "2026-03-07");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 3, 8, 5, 0, 0)), "2026-03-08");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 3, 9, 3, 59, 59)), "2026-03-08");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 3, 9, 4, 0, 0)), "2026-03-09");

  // 2026-11-01 is US DST fall back (EDT -> EST at 02:00 local / 06:00 UTC).
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 1, 3, 59, 59)), "2026-10-31");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 1, 4, 0, 0)), "2026-11-01");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 2, 4, 59, 59)), "2026-11-01");
  EXPECT_EQ(
      current_market_date_et(make_utc(2026, 11, 2, 5, 0, 0)), "2026-11-02");
}

TEST(MarketCalendarTest, ResolveShutdownDeadlineRegularDayEstAndEdt) {
  // Regular EST day: 09:30-16:00 EST (14:30-21:00 UTC) -> 15:45 EST (20:45
  // UTC).
  const storage::market_hours est_day{
      .market_date = "2026-11-20",
      .is_open = true,
      .regular_open = make_utc(2026, 11, 20, 14, 30),
      .regular_close = make_utc(2026, 11, 20, 21, 0),
  };
  EXPECT_EQ(resolve_shutdown_deadline(est_day), make_utc(2026, 11, 20, 20, 45));

  // Regular EDT day: 09:30-16:00 EDT (13:30-20:00 UTC) -> 15:45 EDT (19:45
  // UTC).
  const storage::market_hours edt_day{
      .market_date = "2026-07-15",
      .is_open = true,
      .regular_open = make_utc(2026, 7, 15, 13, 30),
      .regular_close = make_utc(2026, 7, 15, 20, 0),
  };
  EXPECT_EQ(resolve_shutdown_deadline(edt_day), make_utc(2026, 7, 15, 19, 45));
}

TEST(MarketCalendarTest, ResolveShutdownDeadlineEarlyCloseHalfDay) {
  // Day after Thanksgiving (2026-11-27, EST): 09:30-13:00 EST (14:30-18:00 UTC)
  // -> 12:45 EST (17:45 UTC).
  const storage::market_hours early_close{
      .market_date = "2026-11-27",
      .is_open = true,
      .regular_open = make_utc(2026, 11, 27, 14, 30),
      .regular_close = make_utc(2026, 11, 27, 18, 0),
  };
  EXPECT_EQ(
      resolve_shutdown_deadline(early_close), make_utc(2026, 11, 27, 17, 45));
}

TEST(MarketCalendarTest, ResolveShutdownDeadlineClosedHolidayReturnsNullopt) {
  const storage::market_hours holiday{
      .market_date = "2026-12-25",
      .is_open = false,
  };
  EXPECT_EQ(resolve_shutdown_deadline(holiday), std::nullopt);
}

TEST(MarketCalendarTest, ResolveShutdownDeadlineOpenWithoutRegularCloseThrows) {
  const storage::market_hours invalid_hours{
      .market_date = "2026-11-20",
      .is_open = true,
      .regular_open = make_utc(2026, 11, 20, 14, 30),
      .regular_close = std::nullopt,
  };
  EXPECT_THROW(
      (void)resolve_shutdown_deadline(invalid_hours), std::runtime_error);
}

} // namespace
} // namespace howling
