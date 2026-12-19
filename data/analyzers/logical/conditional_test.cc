#include "data/analyzers/logical/conditional.h"

#include <chrono>
#include <memory>
#include <stdexcept>
#include <utility>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/condition.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/analyzers/logical/load_logical_analyzer.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::std::chrono::year;

// Returns a UTC timestamp for the given market hour and minute on 2026-12-10
// (Thursday, standard time offset UTC-5).
system_clock::time_point make_market_time(int hour, int minute) {
  return sys_days{year{2026} / month{12} / day{10}} + hours{hour + 5} +
      minutes{minute};
}

class tracking_fake_analyzer : public analyzer {
public:
  explicit tracking_fake_analyzer(fake_analyzer* inner) : _inner(inner) {}

  decision analyze(stock::Symbol symbol, const trading_state& data) override {
    return _inner->analyze(symbol, data);
  }

private:
  fake_analyzer* _inner;
};

TEST(ConditionalTest, RejectsNullConditionOrThenAnalyzer) {
  EXPECT_THROW(
      conditional_analyzer(
          nullptr,
          std::make_unique<fake_analyzer>(),
          std::make_unique<fake_analyzer>()),
      std::invalid_argument);
  EXPECT_THROW(
      conditional_analyzer(
          std::make_unique<state_predicate_condition>(
              Analyzer::Logical::Condition::MARKET_OPEN),
          nullptr,
          std::make_unique<fake_analyzer>()),
      std::invalid_argument);
}

TEST(ConditionalTest, RoutesToThenOrElseWithoutEvaluatingUntakenBranch) {
  fake_analyzer then_probe(decision{.act = action::BUY, .confidence = 0.85});
  fake_analyzer else_probe(decision{.act = action::SELL, .confidence = 0.65});

  conditional_analyzer brancher(
      std::make_unique<state_predicate_condition>(
          Analyzer::Logical::Condition::CAN_SELL),
      std::make_unique<tracking_fake_analyzer>(&then_probe),
      std::make_unique<tracking_fake_analyzer>(&else_probe));

  // Condition false -> evaluates else_analyzer only.
  trading_state flat_state{};
  const decision false_result = brancher.analyze(stock::AAPL, flat_state);
  EXPECT_EQ(false_result.act, action::SELL);
  EXPECT_DOUBLE_EQ(false_result.confidence, 0.65);
  EXPECT_EQ(then_probe.total_calls(), 0);
  EXPECT_EQ(else_probe.total_calls(), 1);

  // Condition true -> evaluates then_analyzer only.
  trading_state holding_state{};
  holding_state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 3});
  const decision true_result = brancher.analyze(stock::AAPL, holding_state);
  EXPECT_EQ(true_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(true_result.confidence, 0.85);
  EXPECT_EQ(then_probe.total_calls(), 1);
  EXPECT_EQ(else_probe.total_calls(), 1);
}

TEST(ConditionalTest, ReturnsNoActionWhenFalseWithoutElseAnalyzer) {
  fake_analyzer then_probe(decision{.act = action::BUY, .confidence = 0.9});

  conditional_analyzer brancher(
      std::make_unique<state_predicate_condition>(
          Analyzer::Logical::Condition::CAN_SELL),
      std::make_unique<tracking_fake_analyzer>(&then_probe));

  trading_state flat_state{};
  const decision false_result = brancher.analyze(stock::NVDA, flat_state);
  EXPECT_EQ(false_result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(false_result.confidence, 0.0);
  EXPECT_EQ(then_probe.total_calls(), 0);

  trading_state holding_state{};
  holding_state.positions[stock::NVDA].push_back(
      {.symbol = stock::NVDA, .price = 200.0, .quantity = 1});
  const decision true_result = brancher.analyze(stock::NVDA, holding_state);
  EXPECT_EQ(true_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(true_result.confidence, 0.9);
  EXPECT_EQ(then_probe.total_calls(), 1);
}

TEST(ConditionalTest, LoadLogicalAnalyzerRejectsMissingConditionalFields) {
  const analyzer_loader loader = [](const Analyzer&) {
    return std::make_unique<fake_analyzer>(NO_ACTION);
  };

  Analyzer::Logical missing_condition;
  missing_condition.mutable_conditional()
      ->mutable_then_analyzer()
      ->mutable_noop();
  EXPECT_THROW(
      (void)load_logical_analyzer(missing_condition, loader),
      std::invalid_argument);

  Analyzer::Logical missing_then;
  missing_then.mutable_conditional()->mutable_condition()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  EXPECT_THROW(
      (void)load_logical_analyzer(missing_then, loader), std::invalid_argument);
}

TEST(ConditionalTest, LoadAnalyzerProtoWiringWithAndWithoutElse) {
  // Conditional: if MARKET_OPEN then MarketHours(default) else Noop.
  Analyzer with_else_proto;
  Analyzer::Logical::Conditional* with_else =
      with_else_proto.mutable_logical()->mutable_conditional();
  with_else->mutable_condition()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  with_else->mutable_then_analyzer()->mutable_market_hours();
  with_else->mutable_else_analyzer()->mutable_noop();

  std::unique_ptr<analyzer> loaded_with_else = load_analyzer(with_else_proto);
  ASSERT_NE(loaded_with_else, nullptr);

  // During regular open mid-day (11:00 ET), MarketHours returns NO_ACTION.
  trading_state open_state{};
  open_state.time_now.store(make_market_time(11, 0));
  EXPECT_EQ(
      loaded_with_else->analyze(stock::AAPL, open_state).act,
      action::NO_ACTION);

  // During regular 15:00 ET, MarketHours returns HOLD 1.0.
  trading_state late_open_state{};
  late_open_state.time_now.store(make_market_time(15, 0));
  const decision late_decision =
      loaded_with_else->analyze(stock::AAPL, late_open_state);
  EXPECT_EQ(late_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(late_decision.confidence, 1.0);

  // Closed market routes to else_analyzer (Noop -> NO_ACTION).
  trading_state closed_state{};
  closed_state.time_now.store(make_market_time(8, 0));
  EXPECT_EQ(
      loaded_with_else->analyze(stock::AAPL, closed_state).act,
      action::NO_ACTION);

  // Without else_analyzer: if NOT MARKET_OPEN then MarketHours (HOLD 1.0), else
  // NO_ACTION.
  Analyzer without_else_proto;
  Analyzer::Logical::Conditional* without_else =
      without_else_proto.mutable_logical()->mutable_conditional();
  without_else->mutable_condition()->mutable_not_()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  without_else->mutable_then_analyzer()->mutable_market_hours();

  std::unique_ptr<analyzer> loaded_without_else =
      load_analyzer(without_else_proto);
  ASSERT_NE(loaded_without_else, nullptr);

  const decision closed_decision =
      loaded_without_else->analyze(stock::AAPL, closed_state);
  EXPECT_EQ(closed_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(closed_decision.confidence, 1.0);

  const decision open_decision =
      loaded_without_else->analyze(stock::AAPL, late_open_state);
  EXPECT_EQ(open_decision.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(open_decision.confidence, 0.0);
}

} // namespace
} // namespace howling::logical
