#include "data/analyzers/logical/priority.h"

#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/candle.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

TEST(PriorityAnalyzerTest, RejectsEmptyAndNullChildren) {
  std::vector<std::unique_ptr<analyzer>> empty_children;
  EXPECT_THROW(
      priority_analyzer(std::move(empty_children)), std::invalid_argument);

  std::vector<std::unique_ptr<analyzer>> with_null;
  with_null.push_back(std::make_unique<fake_analyzer>(NO_ACTION));
  with_null.push_back(nullptr);
  EXPECT_THROW(priority_analyzer(std::move(with_null)), std::invalid_argument);
}

TEST(PriorityAnalyzerTest, ReturnsFirstNonNoActionDecision) {
  std::vector<std::unique_ptr<analyzer>> children;
  children.push_back(std::make_unique<fake_analyzer>(NO_ACTION));
  children.push_back(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.75}));
  children.push_back(
      std::make_unique<fake_analyzer>(
          decision{.act = action::SELL, .confidence = 0.9}));

  priority_analyzer priority(std::move(children));
  const trading_state state{};
  const decision result = priority.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.75);
}

TEST(PriorityAnalyzerTest, ReturnsFirstHoldBeforeLaterSignals) {
  std::vector<std::unique_ptr<analyzer>> children;
  children.push_back(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.4}));
  children.push_back(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.85}));

  priority_analyzer priority(std::move(children));
  const trading_state state{};
  const decision result = priority.analyze(stock::NVDA, state);
  EXPECT_EQ(result.act, action::HOLD);
  EXPECT_DOUBLE_EQ(result.confidence, 0.4);
}

TEST(PriorityAnalyzerTest, ReturnsNoActionWhenAllChildrenReturnNoAction) {
  std::vector<std::unique_ptr<analyzer>> children;
  children.push_back(std::make_unique<fake_analyzer>(NO_ACTION));
  children.push_back(std::make_unique<fake_analyzer>(NO_ACTION));

  priority_analyzer priority(std::move(children));
  const trading_state state{};
  const decision result = priority.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

TEST(PriorityAnalyzerTest, EvaluatesAllChildrenWhenShortCircuitIsFalse) {
  auto first_owned = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::BUY, .confidence = 0.7},
      NO_ACTION,
  });
  auto second_owned = std::make_unique<fake_analyzer>(NO_ACTION);
  // Stateful third child requires two warmup bars before emitting SELL.
  auto third_owned = std::make_unique<fake_analyzer>(std::vector<decision>{
      NO_ACTION,
      NO_ACTION,
      {.act = action::SELL, .confidence = 0.65},
  });

  fake_analyzer* first = first_owned.get();
  fake_analyzer* second = second_owned.get();
  fake_analyzer* third = third_owned.get();

  std::vector<std::unique_ptr<analyzer>> children;
  children.push_back(std::move(first_owned));
  children.push_back(std::move(second_owned));
  children.push_back(std::move(third_owned));

  priority_analyzer priority(std::move(children));
  const trading_state state{};

  const decision bar1 = priority.analyze(stock::AAPL, state);
  EXPECT_EQ(bar1.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar1.confidence, 0.8);
  EXPECT_EQ(first->total_calls(), 1);
  EXPECT_EQ(second->total_calls(), 1);
  EXPECT_EQ(third->total_calls(), 1);

  const decision bar2 = priority.analyze(stock::AAPL, state);
  EXPECT_EQ(bar2.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar2.confidence, 0.7);
  EXPECT_EQ(first->total_calls(), 2);
  EXPECT_EQ(second->total_calls(), 2);
  EXPECT_EQ(third->total_calls(), 2);

  // First child drops out on bar 3; third child is already warm and fires.
  const decision bar3 = priority.analyze(stock::AAPL, state);
  EXPECT_EQ(bar3.act, action::SELL);
  EXPECT_DOUBLE_EQ(bar3.confidence, 0.65);
  EXPECT_EQ(first->total_calls(), 3);
  EXPECT_EQ(second->total_calls(), 3);
  EXPECT_EQ(third->total_calls(), 3);
}

TEST(PriorityAnalyzerTest, LoadAnalyzerSupportsPriorityProto) {
  Analyzer proto;
  Analyzer::Logical::Priority* priority_proto =
      proto.mutable_logical()->mutable_priority();
  priority_proto->add_children()->mutable_noop();
  Analyzer::Profit* profit_proto =
      priority_proto->add_children()->mutable_profit();
  profit_proto->set_minimum_profit(0.5);
  profit_proto->set_confidence_scaler(1.0);

  std::unique_ptr<analyzer> loaded = load_analyzer(proto);
  ASSERT_NE(loaded, nullptr);

  // First child (noop) emits NO_ACTION, so second child (profit) decides.
  trading_state state{};
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  Candle candle;
  candle.set_close(102.0);
  state.market[stock::AAPL].one_minute.push_back({.candle = candle});

  const decision result = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::SELL);
  EXPECT_GT(result.confidence, 0.0);

  Analyzer invalid_proto;
  invalid_proto.mutable_logical()->mutable_priority();
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);
}

} // namespace
} // namespace howling::logical
