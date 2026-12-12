#include "data/analyzers/market_hours.h"

#include <chrono>

#include "data/analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::std::chrono::year;

// Returns a UTC timestamp corresponding to the given ET hour and minute on
// Thursday, 2026-12-10 (EST = UTC-5).
system_clock::time_point make_et_time(int hour_et, int minute_et) {
  return sys_days{year{2026} / month{12} / day{10}} + hours{hour_et + 5} +
      minutes{minute_et};
}

trading_state make_state(int hour_et, int minute_et, bool holding_shares) {
  trading_state state{};
  state.time_now.store(make_et_time(hour_et, minute_et));
  if (holding_shares) {
    state.positions[stock::AAPL].push_back(
        {.symbol = stock::AAPL, .price = 100.0, .quantity = 5});
  }
  return state;
}

TEST(MarketHoursAnalyzerTest, HoldsBeforeTenAmAndWhenClosed) {
  market_hours_analyzer analyzer;

  // Pre-market (9:00 AM ET).
  const trading_state pre_market_state =
      make_state(9, 0, /*holding_shares=*/true);
  EXPECT_FALSE(analyzer.is_trading_allowed(pre_market_state));
  decision pre_market = analyzer.analyze(stock::AAPL, pre_market_state);
  EXPECT_EQ(pre_market.act, action::HOLD);
  EXPECT_DOUBLE_EQ(pre_market.confidence, 1.0);

  // Opening 30-minute buffer (9:45 AM ET).
  const trading_state open_buffer_state =
      make_state(9, 45, /*holding_shares=*/true);
  EXPECT_FALSE(analyzer.is_trading_allowed(open_buffer_state));
  decision open_buffer = analyzer.analyze(stock::AAPL, open_buffer_state);
  EXPECT_EQ(open_buffer.act, action::HOLD);
  EXPECT_DOUBLE_EQ(open_buffer.confidence, 1.0);

  // Market closed (4:00 PM ET).
  const trading_state after_close_state =
      make_state(16, 0, /*holding_shares=*/true);
  EXPECT_FALSE(analyzer.is_trading_allowed(after_close_state));
  decision after_close = analyzer.analyze(stock::AAPL, after_close_state);
  EXPECT_EQ(after_close.act, action::HOLD);
  EXPECT_DOUBLE_EQ(after_close.confidence, 1.0);
}

TEST(MarketHoursAnalyzerTest, NoActionDuringRegularMidDayHours) {
  market_hours_analyzer analyzer;

  for (const auto& [hour, minute] : std::initializer_list<std::pair<int, int>>{
           {10, 0}, {12, 30}, {13, 59}}) {
    const trading_state flat_state =
        make_state(hour, minute, /*holding_shares=*/false);
    EXPECT_TRUE(analyzer.is_trading_allowed(flat_state));
    decision flat = analyzer.analyze(stock::AAPL, flat_state);
    EXPECT_EQ(flat.act, action::NO_ACTION);
    EXPECT_DOUBLE_EQ(flat.confidence, 0.0);

    const trading_state holding_state =
        make_state(hour, minute, /*holding_shares=*/true);
    EXPECT_TRUE(analyzer.is_trading_allowed(holding_state));
    decision holding = analyzer.analyze(stock::AAPL, holding_state);
    EXPECT_EQ(holding.act, action::NO_ACTION);
    EXPECT_DOUBLE_EQ(holding.confidence, 0.0);
  }
}

TEST(MarketHoursAnalyzerTest, TapersHoldConfidenceFromTwoPmToThreePm) {
  market_hours_analyzer analyzer;

  // 2:00 PM ET -> HOLD with confidence 0.0 (even when holding shares).
  decision at_2pm =
      analyzer.analyze(stock::AAPL, make_state(14, 0, /*holding_shares=*/true));
  EXPECT_EQ(at_2pm.act, action::HOLD);
  EXPECT_DOUBLE_EQ(at_2pm.confidence, 0.0);

  // 2:15 PM ET -> HOLD with confidence 0.25.
  decision at_215pm = analyzer.analyze(
      stock::AAPL, make_state(14, 15, /*holding_shares=*/true));
  EXPECT_EQ(at_215pm.act, action::HOLD);
  EXPECT_NEAR(at_215pm.confidence, 0.25, 1e-9);

  // 2:30 PM ET -> HOLD with confidence 0.50 (no forced sell yet).
  decision at_230pm = analyzer.analyze(
      stock::AAPL, make_state(14, 30, /*holding_shares=*/true));
  EXPECT_EQ(at_230pm.act, action::HOLD);
  EXPECT_NEAR(at_230pm.confidence, 0.5, 1e-9);

  // 2:45 PM ET -> HOLD with confidence 0.75 (no forced sell yet).
  decision at_245pm = analyzer.analyze(
      stock::AAPL, make_state(14, 45, /*holding_shares=*/true));
  EXPECT_EQ(at_245pm.act, action::HOLD);
  EXPECT_NEAR(at_245pm.confidence, 0.75, 1e-9);
}

TEST(
    MarketHoursAnalyzerTest,
    HoldsAtFullConfidenceBetweenThreePmAndThreeThirty) {
  market_hours_analyzer analyzer;

  for (const auto& [hour, minute] : std::initializer_list<std::pair<int, int>>{
           {15, 0}, {15, 15}, {15, 29}}) {
    decision holding = analyzer.analyze(
        stock::AAPL, make_state(hour, minute, /*holding_shares=*/true));
    EXPECT_EQ(holding.act, action::HOLD);
    EXPECT_DOUBLE_EQ(holding.confidence, 1.0);

    decision flat = analyzer.analyze(
        stock::AAPL, make_state(hour, minute, /*holding_shares=*/false));
    EXPECT_EQ(flat.act, action::HOLD);
    EXPECT_DOUBLE_EQ(flat.confidence, 1.0);
  }
}

TEST(MarketHoursAnalyzerTest, ForceSellsStartingAtThreeThirtyPm) {
  market_hours_analyzer analyzer;

  for (const auto& [hour, minute] : std::initializer_list<std::pair<int, int>>{
           {15, 30}, {15, 45}, {15, 59}}) {
    decision holding = analyzer.analyze(
        stock::AAPL, make_state(hour, minute, /*holding_shares=*/true));
    EXPECT_EQ(holding.act, action::SELL);
    EXPECT_DOUBLE_EQ(holding.confidence, 1.0);

    decision flat = analyzer.analyze(
        stock::AAPL, make_state(hour, minute, /*holding_shares=*/false));
    EXPECT_EQ(flat.act, action::HOLD);
    EXPECT_DOUBLE_EQ(flat.confidence, 1.0);
  }
}

} // namespace
} // namespace howling
