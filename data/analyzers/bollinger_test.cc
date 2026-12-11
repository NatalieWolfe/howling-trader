#include "data/analyzers/bollinger.h"

#include <limits>
#include <memory>
#include <stdexcept>

#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/candle.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

Candle make_candle(double close, double high, double low) {
  Candle candle;
  candle.set_open(close);
  candle.set_high(high);
  candle.set_low(low);
  candle.set_close(close);
  candle.set_volume(100);
  return candle;
}

// Seeds 19 alternating closes of 99.0 and 101.0 (10 at 99.0, 9 at 101.0). When
// the 20th candle closes at 101.0, the 20-minute window has mean = 100.0,
// stddev = 1.0, upper band = 102.0, and lower band = 98.0.
void seed_nineteen_candles(trading_state& state, stock::Symbol symbol) {
  for (int i = 0; i < 19; ++i) {
    const double close = (i % 2 == 0) ? 99.0 : 101.0;
    add_next_minute(state.market[symbol], make_candle(close, close, close));
  }
}

TEST(BollingerAnalyzerTest, RejectsInvalidOptions) {
  EXPECT_THROW(
      bollinger_analyzer(bollinger_options{.confidence_scaler = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      bollinger_analyzer(bollinger_options{.confidence_scaler = -1.0}),
      std::invalid_argument);
  EXPECT_THROW(
      bollinger_analyzer(
          bollinger_options{
              .confidence_scaler = std::numeric_limits<double>::quiet_NaN()}),
      std::invalid_argument);
  EXPECT_THROW(
      bollinger_analyzer(
          bollinger_options{
              .confidence_scaler = std::numeric_limits<double>::infinity()}),
      std::invalid_argument);
}

TEST(BollingerAnalyzerTest, MissingSymbolOrWarmupReturnsNoAction) {
  bollinger_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;

  EXPECT_EQ(analyzer.analyze(stock::AAPL, state).act, action::NO_ACTION);

  seed_nineteen_candles(state, stock::AAPL);
  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

TEST(BollingerAnalyzerTest, ZeroStddevReturnsNoAction) {
  bollinger_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});

  for (int i = 0; i < 19; ++i) {
    add_next_minute(
        state.market[stock::AAPL], make_candle(100.0, 100.0, 100.0));
  }
  // 20th candle still closes at 100.0 (stddev = 0), but wicks outside.
  add_next_minute(state.market[stock::AAPL], make_candle(100.0, 105.0, 95.0));

  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

TEST(BollingerAnalyzerTest, InsideBandsReturnsNoAction) {
  bollinger_analyzer analyzer;
  trading_state state{};
  state.available_funds = 10000.0;
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});

  seed_nineteen_candles(state, stock::AAPL);
  // 20th candle keeps high == upper band (102.0) and low == lower band (98.0).
  add_next_minute(state.market[stock::AAPL], make_candle(101.0, 102.0, 98.0));

  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

TEST(BollingerAnalyzerTest, LowerBandBreachScalesConfidenceContinuously) {
  bollinger_analyzer analyzer;

  // Shallow breach: low = 97.75 is 0.25 stddev below lower band (98.0).
  {
    trading_state state{};
    state.available_funds = 10000.0;
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(
        state.market[stock::AAPL], make_candle(101.0, 101.0, 97.75));

    const decision result = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::BUY);
    EXPECT_NEAR(result.confidence, 0.25, 1e-9);
  }

  // Moderate breach: low = 97.40 is 0.60 stddev below lower band (98.0).
  {
    trading_state state{};
    state.available_funds = 10000.0;
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(state.market[stock::AAPL], make_candle(101.0, 101.0, 97.4));

    const decision result = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::BUY);
    EXPECT_NEAR(result.confidence, 0.6, 1e-9);
  }

  // Deep breach (>= 1 stddev beyond band): clamped to 1.0.
  {
    trading_state state{};
    state.available_funds = 10000.0;
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(state.market[stock::AAPL], make_candle(101.0, 101.0, 96.5));

    const decision result = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::BUY);
    EXPECT_DOUBLE_EQ(result.confidence, 1.0);
  }
}

TEST(BollingerAnalyzerTest, UpperBandBreachScalesConfidenceContinuously) {
  bollinger_analyzer analyzer;

  // Shallow breach: high = 102.30 is 0.30 stddev above upper band (102.0).
  {
    trading_state state{};
    state.positions[stock::AAPL].push_back(
        {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(
        state.market[stock::AAPL], make_candle(101.0, 102.3, 101.0));

    const decision result = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::SELL);
    EXPECT_NEAR(result.confidence, 0.3, 1e-9);
  }

  // Deep breach: high = 103.50 is 1.50 stddev above upper band -> clamped 1.0.
  {
    trading_state state{};
    state.positions[stock::AAPL].push_back(
        {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(
        state.market[stock::AAPL], make_candle(101.0, 103.5, 101.0));

    const decision result = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::SELL);
    EXPECT_DOUBLE_EQ(result.confidence, 1.0);
  }
}

TEST(BollingerAnalyzerTest, RespectsCanBuyAndCanSellGuards) {
  bollinger_analyzer analyzer;

  // Upper band breach without held position returns NO_ACTION.
  {
    trading_state state{};
    state.available_funds = 10000.0;
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(
        state.market[stock::AAPL], make_candle(101.0, 102.5, 101.0));

    EXPECT_EQ(analyzer.analyze(stock::AAPL, state).act, action::NO_ACTION);
  }

  // Lower band breach with insufficient funds returns NO_ACTION.
  {
    trading_state state{};
    state.available_funds = 50.0;
    seed_nineteen_candles(state, stock::AAPL);
    add_next_minute(state.market[stock::AAPL], make_candle(101.0, 101.0, 97.5));

    EXPECT_EQ(analyzer.analyze(stock::AAPL, state).act, action::NO_ACTION);
  }
}

TEST(BollingerAnalyzerTest, CustomConfidenceScalerScalesOutput) {
  bollinger_analyzer analyzer(bollinger_options{.confidence_scaler = 2.0});
  trading_state state{};
  state.available_funds = 10000.0;
  seed_nineteen_candles(state, stock::AAPL);
  // 0.25 stddev below lower band * 2.0 scaler = 0.50 confidence.
  add_next_minute(state.market[stock::AAPL], make_candle(101.0, 101.0, 97.75));

  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_NEAR(result.confidence, 0.5, 1e-9);
}

TEST(BollingerAnalyzerTest, LoadAnalyzerSupportsStringAndProto) {
  std::unique_ptr<analyzer> by_name = load_analyzer("bollinger");
  ASSERT_NE(by_name, nullptr);

  trading_state state{};
  state.available_funds = 10000.0;
  seed_nineteen_candles(state, stock::AAPL);
  add_next_minute(state.market[stock::AAPL], make_candle(101.0, 101.0, 97.75));

  // Default proto uses confidence_scaler = 1.0 -> 0.25 confidence.
  Analyzer default_proto;
  default_proto.mutable_bollinger();
  std::unique_ptr<analyzer> default_loaded = load_analyzer(default_proto);
  ASSERT_NE(default_loaded, nullptr);
  const decision default_result = default_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(default_result.act, action::BUY);
  EXPECT_NEAR(default_result.confidence, 0.25, 1e-9);

  // Custom proto scales confidence by 2.0 -> 0.50 confidence.
  Analyzer custom_proto;
  custom_proto.mutable_bollinger()->set_confidence_scaler(2.0);
  std::unique_ptr<analyzer> custom_loaded = load_analyzer(custom_proto);
  ASSERT_NE(custom_loaded, nullptr);
  const decision custom_result = custom_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(custom_result.act, action::BUY);
  EXPECT_NEAR(custom_result.confidence, 0.5, 1e-9);

  // Invalid negative scaler throws std::invalid_argument.
  Analyzer invalid_proto;
  invalid_proto.mutable_bollinger()->set_confidence_scaler(-1.0);
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);
}

} // namespace
} // namespace howling
