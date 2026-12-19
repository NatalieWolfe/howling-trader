#include "data/analyzers/profit.h"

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

ABSL_DECLARE_FLAG(double, profit_minimum);
ABSL_DECLARE_FLAG(double, profit_confidence_scaler);

namespace howling {
namespace {

Candle make_candle(double close) {
  Candle candle;
  candle.set_open(close);
  candle.set_high(close);
  candle.set_low(close);
  candle.set_close(close);
  candle.set_volume(100);
  return candle;
}

trading_state make_state(double market_close) {
  trading_state state{};
  add_next_minute(state.market[stock::AAPL], make_candle(market_close));
  return state;
}

TEST(ProfitAnalyzerTest, RejectsInvalidOptions) {
  const double nan_value = std::numeric_limits<double>::quiet_NaN();
  const double inf_value = std::numeric_limits<double>::infinity();

  EXPECT_THROW(
      profit_analyzer(profit_options{.minimum_profit = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.minimum_profit = -0.5}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.minimum_profit = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.minimum_profit = inf_value}),
      std::invalid_argument);

  EXPECT_THROW(
      profit_analyzer(profit_options{.confidence_scaler = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.confidence_scaler = -1.0}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.confidence_scaler = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      profit_analyzer(profit_options{.confidence_scaler = inf_value}),
      std::invalid_argument);

  {
    absl::FlagSaver flag_saver;
    absl::SetFlag(&FLAGS_profit_minimum, 0.0);
    EXPECT_THROW((void)profit_analyzer(), std::invalid_argument);
  }
  {
    absl::FlagSaver flag_saver;
    absl::SetFlag(&FLAGS_profit_confidence_scaler, -1.0);
    EXPECT_THROW((void)profit_analyzer(), std::invalid_argument);
  }
}

TEST(ProfitAnalyzerTest, MissingPositionOrMarketReturnsNoAction) {
  profit_analyzer analyzer;

  // Empty state (no positions, no market data).
  trading_state empty_state{};
  EXPECT_EQ(analyzer.analyze(stock::AAPL, empty_state).act, action::NO_ACTION);

  // Empty positions vector for symbol.
  trading_state empty_positions_state = make_state(105.0);
  empty_positions_state.positions[stock::AAPL];
  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, empty_positions_state).act,
      action::NO_ACTION);

  // Held position with missing market data.
  trading_state missing_market_state{};
  missing_market_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, missing_market_state).act,
      action::NO_ACTION);

  // Held position with empty one_minute series.
  missing_market_state.market[stock::AAPL] = aggregations{};
  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, missing_market_state).act,
      action::NO_ACTION);

  // Non-finite current close price returns NO_ACTION.
  trading_state nan_price_state =
      make_state(std::numeric_limits<double>::quiet_NaN());
  nan_price_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  EXPECT_EQ(
      analyzer.analyze(stock::AAPL, nan_price_state).act, action::NO_ACTION);
}

TEST(ProfitAnalyzerTest, BelowMinimumProfitReturnsNoAction) {
  profit_analyzer analyzer(
      profit_options{.minimum_profit = 0.25, .confidence_scaler = 1.0});
  trading_state state = make_state(100.20);
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 5});

  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

TEST(ProfitAnalyzerTest, UsesLowestPositionPriceAndScalesConfidence) {
  profit_analyzer analyzer(
      profit_options{.minimum_profit = 0.1, .confidence_scaler = 0.5});

  // Two lots: 105.0 (underwater) and 100.0 (profitable). Current = 100.20.
  // profit = 0.20; ((0.20 - 0.10) / 0.10 + 0.01) * 0.5 = 1.01 * 0.5 = 0.505.
  trading_state state = make_state(100.20);
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 105.0, .quantity = 2});
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 3});

  const decision result = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::SELL);
  EXPECT_NEAR(result.confidence, 0.505, 1e-9);

  // Large profit clamps confidence at 1.0.
  trading_state high_profit_state = make_state(101.0);
  high_profit_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  const decision clamped = analyzer.analyze(stock::AAPL, high_profit_state);
  EXPECT_EQ(clamped.act, action::SELL);
  EXPECT_DOUBLE_EQ(clamped.confidence, 1.0);

  // Exact minimum_profit threshold emits SELL with 0.01 * confidence_scaler.
  trading_state exact_state = make_state(100.10);
  exact_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  const decision exact_result = analyzer.analyze(stock::AAPL, exact_state);
  EXPECT_EQ(exact_result.act, action::SELL);
  EXPECT_NEAR(exact_result.confidence, 0.005, 1e-9);
}

TEST(ProfitAnalyzerTest, DefaultConstructorRespectsFlags) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_profit_minimum, 0.5);
  absl::SetFlag(&FLAGS_profit_confidence_scaler, 0.4);

  profit_analyzer analyzer;

  // Profit 0.30 is below flag minimum 0.50 -> NO_ACTION.
  trading_state below_state = make_state(100.30);
  below_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  EXPECT_EQ(analyzer.analyze(stock::AAPL, below_state).act, action::NO_ACTION);

  // Profit 1.00 -> ((1.00 - 0.50) / 0.50 + 0.01) * 0.4 = 1.01 * 0.4 = 0.404.
  trading_state above_state = make_state(101.00);
  above_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  const decision result = analyzer.analyze(stock::AAPL, above_state);
  EXPECT_EQ(result.act, action::SELL);
  EXPECT_NEAR(result.confidence, 0.404, 1e-9);
}

TEST(ProfitAnalyzerTest, LoadAnalyzerSupportsStringAndProto) {
  EXPECT_NE(load_analyzer("profit"), nullptr);

  trading_state state = make_state(100.20);
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});

  // Empty Profit proto uses defaults (0.1, 1.0) -> confidence 1.0 (clamped).
  Analyzer default_proto;
  default_proto.mutable_profit();
  std::unique_ptr<analyzer> default_loaded = load_analyzer(default_proto);
  ASSERT_NE(default_loaded, nullptr);
  const decision default_result = default_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(default_result.act, action::SELL);
  EXPECT_DOUBLE_EQ(default_result.confidence, 1.0);

  // Custom Profit proto: minimum_profit = 0.1, confidence_scaler = 0.2 ->
  // 0.202.
  Analyzer custom_proto;
  custom_proto.mutable_profit()->set_minimum_profit(0.1);
  custom_proto.mutable_profit()->set_confidence_scaler(0.2);
  std::unique_ptr<analyzer> custom_loaded = load_analyzer(custom_proto);
  ASSERT_NE(custom_loaded, nullptr);
  const decision custom_result = custom_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(custom_result.act, action::SELL);
  EXPECT_NEAR(custom_result.confidence, 0.202, 1e-9);

  // Explicit 0.0 on optional proto fields throws std::invalid_argument.
  Analyzer zero_min_proto;
  zero_min_proto.mutable_profit()->set_minimum_profit(0.0);
  EXPECT_THROW((void)load_analyzer(zero_min_proto), std::invalid_argument);

  Analyzer negative_scaler_proto;
  negative_scaler_proto.mutable_profit()->set_confidence_scaler(-0.5);
  EXPECT_THROW(
      (void)load_analyzer(negative_scaler_proto), std::invalid_argument);
}

} // namespace
} // namespace howling
