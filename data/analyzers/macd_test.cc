#include "data/analyzers/macd.h"

#include <chrono>
#include <limits>
#include <memory>
#include <stdexcept>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/candle.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(double, macd_crossover_scaler);

namespace howling {
namespace {

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::std::chrono::year;

// Returns a UTC timestamp for the given market hour and minute on
// Thursday, 2026-12-10.
system_clock::time_point make_market_time(int hour, int minute) {
  return sys_days{year{2026} / month{12} / day{10}} + hours{hour + 5} +
      minutes{minute};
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

window make_macd_window(int count, double fast_line, double signal_line) {
  window entry{};
  entry.candle = make_candle(100.0);
  entry.count = count;
  entry.macd_fast_line = fast_line;
  entry.macd_signal_line = signal_line;
  return entry;
}

void seed_bullish_crossover(trading_state& state, stock::Symbol symbol) {
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point end_time = make_market_time(11, 30);
  for (int i = 0; i < TOTAL_BARS; ++i) {
    state.time_now.store(end_time - minutes{TOTAL_BARS - 1 - i});
    double close = 100.0;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      close = 100.0 - 0.01 * static_cast<double>(i - 9);
    } else if (i == TOTAL_BARS - 1) {
      close = 100.0 - 0.01 * 14.0 + 0.35;
    }
    add_next_minute(state.market[symbol], make_candle(close));
  }
}

void seed_bearish_cross_under(trading_state& state, stock::Symbol symbol) {
  constexpr int TOTAL_BARS = 25;
  const system_clock::time_point end_time = make_market_time(11, 30);
  for (int i = 0; i < TOTAL_BARS; ++i) {
    state.time_now.store(end_time - minutes{TOTAL_BARS - 1 - i});
    double close = 100.0;
    if (i >= 10 && i < TOTAL_BARS - 1) {
      close = 100.0 + 0.05 * static_cast<double>(i - 9);
    } else if (i == TOTAL_BARS - 1) {
      close = 98.0;
    }
    add_next_minute(state.market[symbol], make_candle(close));
  }
}

TEST(MacdAnalyzerTest, RejectsInvalidOptions) {
  EXPECT_THROW(macd_crossover_analyzer(nullptr), std::invalid_argument);
  EXPECT_THROW(
      macd_crossover_analyzer(nullptr, macd_options{.crossover_scaler = 5.0}),
      std::invalid_argument);
  EXPECT_THROW(
      macd_crossover_analyzer(
          &aggregations::one_minute, macd_options{.crossover_scaler = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      macd_crossover_analyzer(
          &aggregations::one_minute, macd_options{.crossover_scaler = -2.0}),
      std::invalid_argument);
  EXPECT_THROW(
      macd_crossover_analyzer(
          &aggregations::one_minute,
          macd_options{
              .crossover_scaler = std::numeric_limits<double>::quiet_NaN()}),
      std::invalid_argument);
  EXPECT_THROW(
      macd_crossover_analyzer(
          &aggregations::one_minute,
          macd_options{
              .crossover_scaler = std::numeric_limits<double>::infinity()}),
      std::invalid_argument);

  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_macd_crossover_scaler, 0.0);
  EXPECT_THROW(
      macd_crossover_analyzer(&aggregations::one_minute),
      std::invalid_argument);
}

TEST(MacdAnalyzerTest, MissingSymbolEmptySeriesAndWarmupReturnNoAction) {
  macd_crossover_analyzer analyzer_1m(&aggregations::one_minute);
  trading_state state{};
  state.available_funds = 10000.0;
  state.time_now.store(make_market_time(11, 3));

  // Missing symbol in market map.
  EXPECT_EQ(analyzer_1m.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Present symbol with empty period vector.
  state.market[stock::AAPL] = aggregations{};
  EXPECT_EQ(analyzer_1m.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Zero window_size is guarded safely.
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/0, 0.2, 0.1));
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/0, 0.3, 0.1));
  EXPECT_EQ(analyzer_1m.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Warmup: fewer than 2 * window_size bars for 5m returns NO_ACTION.
  macd_crossover_analyzer analyzer_5m(&aggregations::five_minute);
  trading_state five_min_state{};
  five_min_state.available_funds = 10000.0;
  five_min_state.time_now.store(make_market_time(11, 5));
  for (int i = 0; i < 9; ++i) {
    five_min_state.market[stock::AAPL].five_minute.push_back(
        make_macd_window(/*count=*/5, 0.1 * i, 0.0));
  }
  EXPECT_EQ(
      analyzer_5m.analyze(stock::AAPL, five_min_state).act, action::NO_ACTION);

  // Non-step boundary (minute % 5 != 0) returns NO_ACTION even with >= 10 bars.
  five_min_state.market[stock::AAPL].five_minute.push_back(
      make_macd_window(/*count=*/5, 1.0, 0.0));
  five_min_state.time_now.store(make_market_time(11, 6));
  EXPECT_EQ(
      analyzer_5m.analyze(stock::AAPL, five_min_state).act, action::NO_ACTION);
}

TEST(MacdAnalyzerTest, BullishCrossoverScalesConfidenceAndRespectsCanBuy) {
  trading_state buyable_state{};
  buyable_state.available_funds = 10000.0;
  seed_bullish_crossover(buyable_state, stock::AAPL);

  macd_crossover_analyzer default_analyzer(&aggregations::one_minute);
  const decision default_decision =
      default_analyzer.analyze(stock::AAPL, buyable_state);
  EXPECT_EQ(default_decision.act, action::BUY);
  EXPECT_GT(default_decision.confidence, 0.0);
  EXPECT_LT(default_decision.confidence, 1.0);

  // Doubling crossover_scaler doubles confidence up to 1.0.
  macd_crossover_analyzer double_analyzer(
      &aggregations::one_minute, macd_options{.crossover_scaler = 10.0});
  const decision double_decision =
      double_analyzer.analyze(stock::AAPL, buyable_state);
  EXPECT_EQ(double_decision.act, action::BUY);
  EXPECT_NEAR(
      double_decision.confidence,
      std::min(1.0, default_decision.confidence * 2.0),
      1e-9);

  // Very large scaler clamps confidence to 1.0.
  macd_crossover_analyzer saturated_analyzer(
      &aggregations::one_minute, macd_options{.crossover_scaler = 1000.0});
  const decision saturated_decision =
      saturated_analyzer.analyze(stock::AAPL, buyable_state);
  EXPECT_EQ(saturated_decision.act, action::BUY);
  EXPECT_DOUBLE_EQ(saturated_decision.confidence, 1.0);

  // Insufficient funds turns BUY into HOLD with same confidence.
  trading_state unfunded_state = buyable_state;
  unfunded_state.available_funds = 0.0;
  const decision hold_decision =
      default_analyzer.analyze(stock::AAPL, unfunded_state);
  EXPECT_EQ(hold_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(hold_decision.confidence, default_decision.confidence);
}

TEST(MacdAnalyzerTest, BearishCrossUnderScalesConfidenceAndRespectsCanSell) {
  trading_state holding_state{};
  holding_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 5});
  seed_bearish_cross_under(holding_state, stock::AAPL);

  macd_crossover_analyzer small_scaler(
      &aggregations::one_minute, macd_options{.crossover_scaler = 1.0});
  const decision small_decision =
      small_scaler.analyze(stock::AAPL, holding_state);
  EXPECT_EQ(small_decision.act, action::SELL);
  EXPECT_GT(small_decision.confidence, 0.0);
  EXPECT_LT(small_decision.confidence, 1.0);

  macd_crossover_analyzer large_scaler(
      &aggregations::one_minute, macd_options{.crossover_scaler = 50.0});
  const decision large_decision =
      large_scaler.analyze(stock::AAPL, holding_state);
  EXPECT_EQ(large_decision.act, action::SELL);
  EXPECT_DOUBLE_EQ(large_decision.confidence, 1.0);

  // Flat position turns SELL into HOLD.
  trading_state flat_state = holding_state;
  flat_state.positions.clear();
  const decision flat_decision = small_scaler.analyze(stock::AAPL, flat_state);
  EXPECT_EQ(flat_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(flat_decision.confidence, small_decision.confidence);
}

TEST(MacdAnalyzerTest, UpwardMomentumClampsHoldConfidenceAtOne) {
  trading_state state{};
  state.time_now.store(make_market_time(11, 10));
  // previous_delta = 0.10, current_delta = 0.35 -> delta_slope = 0.25.
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 1.10, 1.00));
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 1.35, 1.00));

  macd_crossover_analyzer moderate(
      &aggregations::one_minute, macd_options{.crossover_scaler = 2.0});
  const decision moderate_decision = moderate.analyze(stock::AAPL, state);
  EXPECT_EQ(moderate_decision.act, action::HOLD);
  EXPECT_NEAR(moderate_decision.confidence, 0.5, 1e-9);

  // 0.25 * 5.0 = 1.25 -> must clamp to 1.0.
  macd_crossover_analyzer clamped(
      &aggregations::one_minute, macd_options{.crossover_scaler = 5.0});
  const decision clamped_decision = clamped.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(clamped_decision.confidence, 1.0);
}

TEST(MacdAnalyzerTest, DefaultConstructorRespectsFlag) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_macd_crossover_scaler, 2.0);

  trading_state state{};
  state.time_now.store(make_market_time(11, 10));
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 1.10, 1.00));
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 1.30, 1.00));

  macd_crossover_analyzer analyzer;
  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::HOLD);
  EXPECT_NEAR(result.confidence, 0.4, 1e-9);
}

TEST(MacdAnalyzerTest, LoadAnalyzerSupportsStringAndProto) {
  EXPECT_NE(load_analyzer("macd"), nullptr);
  EXPECT_NE(load_analyzer("macd1"), nullptr);
  EXPECT_NE(load_analyzer("macd5"), nullptr);
  EXPECT_NE(load_analyzer("macd20"), nullptr);

  trading_state state{};
  state.available_funds = 10000.0;
  state.time_now.store(make_market_time(11, 10));
  // previous_delta = -0.02, current_delta = 0.08 -> delta_slope = 0.10.
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 0.98, 1.00));
  state.market[stock::AAPL].one_minute.push_back(
      make_macd_window(/*count=*/1, 1.08, 1.00));

  // Default crossover_scaler (0.0 in proto) resolves to 5.0 -> 0.50.
  Analyzer default_proto;
  default_proto.mutable_macd()->set_period(Analyzer::ONE);
  std::unique_ptr<analyzer> default_loaded = load_analyzer(default_proto);
  ASSERT_NE(default_loaded, nullptr);
  const decision default_result = default_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(default_result.act, action::BUY);
  EXPECT_NEAR(default_result.confidence, 0.5, 1e-9);

  // Custom crossover_scaler = 8.0 -> 0.80.
  Analyzer custom_proto;
  custom_proto.mutable_macd()->set_period(Analyzer::ONE);
  custom_proto.mutable_macd()->set_crossover_scaler(8.0);
  std::unique_ptr<analyzer> custom_loaded = load_analyzer(custom_proto);
  ASSERT_NE(custom_loaded, nullptr);
  const decision custom_result = custom_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(custom_result.act, action::BUY);
  EXPECT_NEAR(custom_result.confidence, 0.8, 1e-9);

  // Unspecified period throws std::invalid_argument.
  Analyzer missing_period_proto;
  missing_period_proto.mutable_macd();
  EXPECT_THROW(
      (void)load_analyzer(missing_period_proto), std::invalid_argument);

  // Negative crossover_scaler throws std::invalid_argument.
  Analyzer negative_scaler_proto;
  negative_scaler_proto.mutable_macd()->set_period(Analyzer::FIVE);
  negative_scaler_proto.mutable_macd()->set_crossover_scaler(-1.0);
  EXPECT_THROW(
      (void)load_analyzer(negative_scaler_proto), std::invalid_argument);
}

} // namespace
} // namespace howling
