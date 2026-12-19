#include "data/analyzers/market_hours.h"

#include <chrono>
#include <limits>
#include <memory>
#include <stdexcept>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(int, market_hours_exit);

namespace howling {
namespace {

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::std::chrono::year;

// Returns a UTC timestamp corresponding to the given market hour and minute on
// Thursday, 2026-12-10 (standard time offset UTC-5).
system_clock::time_point make_market_time(int hour, int minute) {
  return sys_days{year{2026} / month{12} / day{10}} + hours{hour + 5} +
      minutes{minute};
}

trading_state make_state(int hour, int minute, bool holding_shares) {
  trading_state state{};
  state.time_now.store(make_market_time(hour, minute));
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

TEST(MarketHoursAnalyzerTest, RejectsInvalidOptions) {
  const double nan_value = std::numeric_limits<double>::quiet_NaN();
  const double inf_value = std::numeric_limits<double>::infinity();

  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.open_hour = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.close_hour = inf_value}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{.taper_start_hour = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.buy_cutoff_hour = inf_value}),
      std::invalid_argument);

  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.open_hour = -0.1}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{.open_hour = 24.0, .close_hour = 24.0}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{.open_hour = 0.0, .close_hour = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.close_hour = 24.1}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{.open_hour = 15.0, .close_hour = 15.0}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{.open_hour = 16.0, .close_hour = 15.0}),
      std::invalid_argument);

  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.taper_start_hour = -0.5}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(
          market_hours_options{
              .taper_start_hour = 15.1, .buy_cutoff_hour = 15.0}),
      std::invalid_argument);
  EXPECT_THROW(
      market_hours_analyzer(market_hours_options{.buy_cutoff_hour = 24.5}),
      std::invalid_argument);

  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_market_hours_exit, 16);
  EXPECT_THROW((void)market_hours_analyzer(), std::invalid_argument);
}

TEST(MarketHoursAnalyzerTest, SupportsCustomOptionsAndFractionalOpenHour) {
  market_hours_analyzer analyzer(
      market_hours_options{
          .open_hour = 9.5,
          .close_hour = 15.0,
          .taper_start_hour = 13.0,
          .buy_cutoff_hour = 14.0,
      });

  // 9:29 AM ET is before open_hour (9.5).
  const trading_state before_open = make_state(9, 29, /*holding_shares=*/true);
  EXPECT_FALSE(analyzer.is_trading_allowed(before_open));
  EXPECT_EQ(analyzer.analyze(stock::AAPL, before_open).act, action::HOLD);
  EXPECT_DOUBLE_EQ(analyzer.analyze(stock::AAPL, before_open).confidence, 1.0);

  // 9:30 AM ET is allowed and in mid-day window (< 13.0).
  const trading_state at_open = make_state(9, 30, /*holding_shares=*/true);
  EXPECT_TRUE(analyzer.is_trading_allowed(at_open));
  EXPECT_EQ(analyzer.analyze(stock::AAPL, at_open).act, action::NO_ACTION);

  // 13:30 ET is halfway through taper window [13.0, 14.0] -> HOLD 0.5.
  const decision mid_taper = analyzer.analyze(
      stock::AAPL, make_state(13, 30, /*holding_shares=*/true));
  EXPECT_EQ(mid_taper.act, action::HOLD);
  EXPECT_NEAR(mid_taper.confidence, 0.5, 1e-9);

  // 14:30 ET is past buy_cutoff_hour (14.0) -> HOLD 1.0.
  const decision after_cutoff = analyzer.analyze(
      stock::AAPL, make_state(14, 30, /*holding_shares=*/true));
  EXPECT_EQ(after_cutoff.act, action::HOLD);
  EXPECT_DOUBLE_EQ(after_cutoff.confidence, 1.0);

  // 15:00 ET is at close_hour -> SELL 1.0 when holding, HOLD 1.0 when flat.
  const decision at_close_holding =
      analyzer.analyze(stock::AAPL, make_state(15, 0, /*holding_shares=*/true));
  EXPECT_EQ(at_close_holding.act, action::SELL);
  EXPECT_DOUBLE_EQ(at_close_holding.confidence, 1.0);

  const decision at_close_flat = analyzer.analyze(
      stock::AAPL, make_state(15, 0, /*holding_shares=*/false));
  EXPECT_EQ(at_close_flat.act, action::HOLD);
  EXPECT_DOUBLE_EQ(at_close_flat.confidence, 1.0);
}

TEST(MarketHoursAnalyzerTest, CloseHourTakesPrecedenceOverTaperStartHour) {
  // Custom close_hour earlier than default taper_start_hour (14.0).
  market_hours_analyzer analyzer(market_hours_options{.close_hour = 13.5});

  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, make_state(13, 29, /*holding_shares=*/true))
          .act,
      action::NO_ACTION);

  const decision at_close_holding = analyzer.analyze(
      stock::AAPL, make_state(13, 30, /*holding_shares=*/true));
  EXPECT_EQ(at_close_holding.act, action::SELL);
  EXPECT_DOUBLE_EQ(at_close_holding.confidence, 1.0);

  const decision at_close_flat = analyzer.analyze(
      stock::AAPL, make_state(13, 30, /*holding_shares=*/false));
  EXPECT_EQ(at_close_flat.act, action::HOLD);
  EXPECT_DOUBLE_EQ(at_close_flat.confidence, 1.0);
}

TEST(MarketHoursAnalyzerTest, ZeroTaperWindowBlocksImmediatelyAtTaperStart) {
  market_hours_analyzer analyzer(
      market_hours_options{
          .taper_start_hour = 14.5,
          .buy_cutoff_hour = 14.5,
      });

  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, make_state(14, 29, /*holding_shares=*/true))
          .act,
      action::NO_ACTION);

  const decision at_cutoff = analyzer.analyze(
      stock::AAPL, make_state(14, 30, /*holding_shares=*/true));
  EXPECT_EQ(at_cutoff.act, action::HOLD);
  EXPECT_DOUBLE_EQ(at_cutoff.confidence, 1.0);
}

TEST(MarketHoursAnalyzerTest, DefaultConstructorRespectsFlag) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_market_hours_exit, 13);

  market_hours_analyzer analyzer;
  // Taper window [13.0, 15.0]: 13:30 -> 0.5 / 2.0 = 0.25.
  const decision result = analyzer.analyze(
      stock::AAPL, make_state(13, 30, /*holding_shares=*/true));
  EXPECT_EQ(result.act, action::HOLD);
  EXPECT_NEAR(result.confidence, 0.25, 1e-9);
}

TEST(MarketHoursAnalyzerTest, LoadAnalyzerSupportsStringAndProto) {
  EXPECT_NE(load_analyzer("market_hours"), nullptr);

  // Empty proto uses default schedule (10.0, 15.5, 14.0, 15.0).
  Analyzer default_proto;
  default_proto.mutable_market_hours();
  std::unique_ptr<analyzer> default_loaded = load_analyzer(default_proto);
  ASSERT_NE(default_loaded, nullptr);
  EXPECT_EQ(
      default_loaded
          ->analyze(stock::AAPL, make_state(13, 0, /*holding_shares=*/true))
          .act,
      action::NO_ACTION);
  const decision default_taper = default_loaded->analyze(
      stock::AAPL, make_state(14, 30, /*holding_shares=*/true));
  EXPECT_EQ(default_taper.act, action::HOLD);
  EXPECT_NEAR(default_taper.confidence, 0.5, 1e-9);

  // Custom proto sets open_hour, close_hour, taper_start_hour, buy_cutoff_hour.
  Analyzer custom_proto;
  Analyzer::MarketHours* market_hours = custom_proto.mutable_market_hours();
  market_hours->set_open_hour(9.5f);
  market_hours->set_close_hour(15.0f);
  market_hours->set_taper_start_hour(12.0f);
  market_hours->set_buy_cutoff_hour(14.0f);
  std::unique_ptr<analyzer> custom_loaded = load_analyzer(custom_proto);
  ASSERT_NE(custom_loaded, nullptr);
  EXPECT_EQ(
      custom_loaded
          ->analyze(stock::AAPL, make_state(9, 30, /*holding_shares=*/true))
          .act,
      action::NO_ACTION);
  const decision custom_taper = custom_loaded->analyze(
      stock::AAPL, make_state(13, 0, /*holding_shares=*/true));
  EXPECT_EQ(custom_taper.act, action::HOLD);
  EXPECT_NEAR(custom_taper.confidence, 0.5, 1e-9);
  const decision custom_close = custom_loaded->analyze(
      stock::AAPL, make_state(15, 0, /*holding_shares=*/true));
  EXPECT_EQ(custom_close.act, action::SELL);
  EXPECT_DOUBLE_EQ(custom_close.confidence, 1.0);

  // Custom proto with close_hour < default taper_start_hour still liquidates.
  Analyzer early_close_proto;
  early_close_proto.mutable_market_hours()->set_close_hour(13.5f);
  std::unique_ptr<analyzer> early_close_loaded =
      load_analyzer(early_close_proto);
  ASSERT_NE(early_close_loaded, nullptr);
  const decision early_close_decision = early_close_loaded->analyze(
      stock::AAPL, make_state(13, 30, /*holding_shares=*/true));
  EXPECT_EQ(early_close_decision.act, action::SELL);
  EXPECT_DOUBLE_EQ(early_close_decision.confidence, 1.0);

  // Invalid proto throws std::invalid_argument.
  Analyzer invalid_proto;
  invalid_proto.mutable_market_hours()->set_open_hour(16.0f);
  invalid_proto.mutable_market_hours()->set_close_hour(15.0f);
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);
}

} // namespace
} // namespace howling
