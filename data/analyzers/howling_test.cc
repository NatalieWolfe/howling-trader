#include "data/analyzers/howling.h"

#include <chrono>

#include "data/aggregate.h"
#include "data/analyzer.h"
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

Candle make_candle(double close) {
  Candle candle;
  candle.set_open(close);
  candle.set_high(close + 0.01);
  candle.set_low(close - 0.01);
  candle.set_close(close);
  candle.set_volume(100);
  return candle;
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

} // namespace
} // namespace howling
