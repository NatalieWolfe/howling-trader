#include "data/analyzers/howling.h"

#include <chrono>

#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzers/bollinger.h"
#include "data/analyzers/macd.h"
#include "data/candle.pb.h"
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

Candle make_candle(double close, double high, double low) {
  Candle candle;
  candle.set_open(close);
  candle.set_high(high);
  candle.set_low(low);
  candle.set_close(close);
  candle.set_volume(100);
  return candle;
}

Candle make_candle(double close) {
  return make_candle(close, close + 0.01, close - 0.01);
}

TEST(HowlingAnalyzerTest, WarmupIsTrackedIndependentlyPerSymbol) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  // Both symbols hold a deeply profitable position so profit-taking will fire
  // immediately once that symbol's own 5-bar warmup completes.
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 90.0, .quantity = 5});
  state.positions[stock::NVDA].push_back(
      {.symbol = stock::NVDA, .price = 90.0, .quantity = 5});

  const system_clock::time_point start = make_et_time(11, 0);

  // Warm up AAPL with 5 bars; AAPL should emit SELL on bar 5.
  for (int i = 0; i < 5; ++i) {
    state.time_now.store(start + minutes{i});
    add_next_minute(state.market[stock::AAPL], make_candle(100.0));
    const decision d = analyzer.analyze(stock::AAPL, state);
    if (i < 4) {
      EXPECT_EQ(d.act, action::NO_ACTION);
    } else {
      EXPECT_EQ(d.act, action::SELL);
    }
  }

  // NVDA has not been warmed up yet, so its first 4 calls must still return
  // NO_ACTION despite AAPL already being warmed up.
  for (int i = 0; i < 5; ++i) {
    state.time_now.store(start + minutes{5 + i});
    add_next_minute(state.market[stock::NVDA], make_candle(100.0));
    const decision d = analyzer.analyze(stock::NVDA, state);
    if (i < 4) {
      EXPECT_EQ(d.act, action::NO_ACTION);
    } else {
      EXPECT_EQ(d.act, action::SELL);
    }
  }
}

TEST(HowlingAnalyzerTest, BearishMacd5OnOneSymbolDoesNotBlockBuyOnAnother) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  // Hold AAPL so a 5-minute MACD cross-under on AAPL emits action::SELL.
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 120.0, .quantity = 5});

  // Run 25 bars ending on a 5-minute boundary (11:25 ET, minute % 5 == 0):
  // - AAPL rises gently then drops sharply on the final 5-minute boundary to
  //   produce a strong 5-minute MACD SELL decision.
  // - NVDA drifts slightly down then jumps on the final bar to produce a clean
  //   1-minute MACD BUY crossover (while NVDA's own 5-minute MACD is NOT SELL).
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point end_time = make_et_time(11, 25);

  decision nvda_final = NO_ACTION;
  for (int i = 0; i < TOTAL_BARS; ++i) {
    state.time_now.store(end_time - minutes{TOTAL_BARS - 1 - i});

    double aapl_close = 100.0;
    if (i >= 5 && i < TOTAL_BARS - 1) {
      aapl_close = 100.0 + 0.5 * static_cast<double>(i - 4);
    } else if (i == TOTAL_BARS - 1) {
      aapl_close = 90.0;
    }

    double nvda_close = 100.0;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      nvda_close = 100.0 - 0.05 * static_cast<double>(i - 9);
    } else if (i == TOTAL_BARS - 1) {
      nvda_close = 100.0 - 0.05 * 14.0 + 3.0;
    }

    add_next_minute(state.market[stock::AAPL], make_candle(aapl_close));
    add_next_minute(state.market[stock::NVDA], make_candle(nvda_close));

    // Analyze AAPL first so a shared _macd5_decisions buffer would be polluted
    // by AAPL's 5-minute SELL right before NVDA is evaluated.
    (void)analyzer.analyze(stock::AAPL, state);
    nvda_final = analyzer.analyze(stock::NVDA, state);
  }

  // Verify AAPL genuinely produced a 5-minute MACD SELL on the final bar.
  macd_crossover_analyzer macd5_check(&aggregations::five_minute);
  ASSERT_EQ(macd5_check.analyze(stock::AAPL, state).act, action::SELL);

  // NVDA's BUY must not be suppressed by AAPL's 5-minute SELL.
  EXPECT_EQ(nvda_final.act, action::BUY);
  EXPECT_GT(nvda_final.confidence, 0.1);
}

// Seeds a warmed-up howling_analyzer and trading_state where the final candle
// lands at (target_hour_et, target_minute_et) and produces a 1-minute MACD
// bullish crossover whose confidence scales with `jump_size`.
decision run_macd_crossover_at(
    int target_hour_et, int target_minute_et, double jump_size) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;

  // 25 bars: 10 flat bars at 100, 14 gentle decline bars to push MACD delta
  // slightly negative, then 1 upward jump bar that crosses MACD positive.
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point target_time =
      make_et_time(target_hour_et, target_minute_et);

  decision last_decision = NO_ACTION;
  for (int i = 0; i < TOTAL_BARS; ++i) {
    const int bars_before_end = TOTAL_BARS - 1 - i;
    state.time_now.store(target_time - minutes{bars_before_end});

    double close = 100.0;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      close = 100.0 - 0.05 * static_cast<double>(i - 9);
    } else if (i == TOTAL_BARS - 1) {
      close = 100.0 - 0.05 * 14.0 + jump_size;
    }

    add_next_minute(state.market[stock::AAPL], make_candle(close));
    last_decision = analyzer.analyze(stock::AAPL, state);
  }
  return last_decision;
}

TEST(HowlingAnalyzerTest, TapersLateDayBuyConfidenceBetweenTwoPmAndThreePm) {
  // Verify a moderate jump produces a mid-range BUY confidence (~0.30) during
  // regular mid-day hours (1:30 PM ET).
  const decision midday_moderate = run_macd_crossover_at(13, 30, 1.5);
  ASSERT_EQ(midday_moderate.act, action::BUY);
  ASSERT_GT(midday_moderate.confidence, 0.15);
  ASSERT_LT(midday_moderate.confidence, 0.50);

  // At 2:00 PM ET (taper = 0.0), the same moderate buy is still allowed.
  const decision two_pm_moderate = run_macd_crossover_at(14, 0, 1.5);
  EXPECT_EQ(two_pm_moderate.act, action::BUY);

  // At 2:30 PM ET (taper = 0.5, required confidence > 0.55), the moderate buy
  // is filtered out while a high-confidence buy still passes.
  const decision two_thirty_moderate = run_macd_crossover_at(14, 30, 1.5);
  EXPECT_EQ(two_thirty_moderate.act, action::NO_ACTION);

  const decision two_thirty_strong = run_macd_crossover_at(14, 30, 5.0);
  EXPECT_EQ(two_thirty_strong.act, action::BUY);
  EXPECT_GT(two_thirty_strong.confidence, 0.55);
}

TEST(HowlingAnalyzerTest, BlocksAllBuysAtAndAfterThreePm) {
  // Even a max-confidence (1.0) buy signal is blocked at 3:00 PM and 3:15 PM.
  const decision at_3pm = run_macd_crossover_at(15, 0, 10.0);
  EXPECT_EQ(at_3pm.act, action::NO_ACTION);

  const decision at_315pm = run_macd_crossover_at(15, 15, 10.0);
  EXPECT_EQ(at_315pm.act, action::NO_ACTION);
}

TEST(
    HowlingAnalyzerTest,
    DoesNotForceSellBeforeThreeThirtyAndForceSellsAtThreeThirty) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  // Hold a flat-P&L position so profit/MACD/Bollinger do not trigger a sell.
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 5});

  // Warm up 20 flat bars ending at 3:15 PM ET (15:15).
  const system_clock::time_point wind_down_time = make_et_time(15, 15);
  for (int i = 0; i < 20; ++i) {
    state.time_now.store(wind_down_time - minutes{19 - i});
    add_next_minute(state.market[stock::AAPL], make_candle(100.0));
    const decision d = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(d.act, action::NO_ACTION);
  }

  // At 3:29 PM ET, still no forced sell.
  state.time_now.store(make_et_time(15, 29));
  add_next_minute(state.market[stock::AAPL], make_candle(100.0));
  EXPECT_EQ(analyzer.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // At 3:30 PM ET, market_hours triggers forced liquidation.
  state.time_now.store(make_et_time(15, 30));
  add_next_minute(state.market[stock::AAPL], make_candle(100.0));
  const decision force_sell = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(force_sell.act, action::SELL);
  EXPECT_DOUBLE_EQ(force_sell.confidence, 1.0);
}

TEST(
    HowlingAnalyzerTest,
    AllowsNaturalProfitSellDuringThreeToThreeThirtyWindDown) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  // Position bought at 90.0 while price is 100.0 -> strong profit-take sell.
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 90.0, .quantity = 5});

  const system_clock::time_point wind_down_time = make_et_time(15, 15);
  decision last_decision = NO_ACTION;
  for (int i = 0; i < 6; ++i) {
    state.time_now.store(wind_down_time - minutes{5 - i});
    add_next_minute(state.market[stock::AAPL], make_candle(100.0));
    last_decision = analyzer.analyze(stock::AAPL, state);
  }

  EXPECT_EQ(last_decision.act, action::SELL);
  EXPECT_GT(last_decision.confidence, 0.8);
}

TEST(HowlingAnalyzerTest, BearishMacdCrossUnderDoesNotTriggerBollingerBuy) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;

  // Rise gently so 1m MACD delta is positive, then drop sharply on the final
  // bar so both:
  // - 1m MACD crosses under -> HOLD (since flat) with confidence > 0.05.
  // - Candle low breaches the lower 20m Bollinger band -> Bollinger BUY.
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point end_time = make_et_time(11, 30);

  decision last_decision = NO_ACTION;
  for (int i = 0; i < TOTAL_BARS; ++i) {
    state.time_now.store(end_time - minutes{TOTAL_BARS - 1 - i});

    double close = 100.0;
    double low = 99.99;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      close = 100.0 + 0.05 * static_cast<double>(i - 9);
      low = close - 0.01;
    } else if (i == TOTAL_BARS - 1) {
      close = 98.0;
      low = 95.0;
    }

    add_next_minute(
        state.market[stock::AAPL], make_candle(close, close + 0.01, low));
    last_decision = analyzer.analyze(stock::AAPL, state);
  }

  // Confirm preconditions: Bollinger signaled BUY and MACD1 emitted a bearish
  // cross-under (HOLD while flat) with confidence > 0.05.
  bollinger_analyzer boll_check;
  macd_crossover_analyzer macd1_check(&aggregations::one_minute);
  ASSERT_EQ(boll_check.analyze(stock::AAPL, state).act, action::BUY);
  const decision macd1_result = macd1_check.analyze(stock::AAPL, state);
  ASSERT_EQ(macd1_result.act, action::HOLD);
  ASSERT_GT(macd1_result.confidence, 0.05);

  // Must NOT buy into a bearish MACD cross-under.
  EXPECT_EQ(last_decision.act, action::NO_ACTION);
}

TEST(HowlingAnalyzerTest, BullishMacdCrossoverConfirmsBollingerBuy) {
  howling_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;

  // Drift down slightly to push MACD1 negative, then bounce modestly on the
  // final bar with a deep lower wick breaching the lower Bollinger band so
  // MACD1 crosses bullish with confidence in (0.05, 0.10] (below the standalone
  // MACD buy threshold of 0.10, isolating the Bollinger BUY branch).
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point end_time = make_et_time(11, 30);

  decision last_decision = NO_ACTION;
  for (int i = 0; i < TOTAL_BARS; ++i) {
    state.time_now.store(end_time - minutes{TOTAL_BARS - 1 - i});

    double close = 100.0;
    double low = 99.99;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      close = 100.0 - 0.01 * static_cast<double>(i - 9);
      low = close - 0.01;
    } else if (i == TOTAL_BARS - 1) {
      close = 100.0 - 0.01 * 14.0 + 0.25;
      low = 95.0;
    }

    add_next_minute(
        state.market[stock::AAPL], make_candle(close, close + 0.01, low));
    last_decision = analyzer.analyze(stock::AAPL, state);
  }

  bollinger_analyzer boll_check;
  macd_crossover_analyzer macd1_check(&aggregations::one_minute);
  ASSERT_EQ(boll_check.analyze(stock::AAPL, state).act, action::BUY);
  const decision macd1_result = macd1_check.analyze(stock::AAPL, state);
  ASSERT_EQ(macd1_result.act, action::BUY);
  ASSERT_GT(macd1_result.confidence, 0.05);
  ASSERT_LE(macd1_result.confidence, 0.1);

  EXPECT_EQ(last_decision.act, action::BUY);
}

} // namespace
} // namespace howling
