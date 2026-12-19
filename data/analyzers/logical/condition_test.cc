#include "data/analyzers/logical/condition.h"

#include <chrono>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/analyzers/logical/load_logical_analyzer.h"
#include "data/candle.pb.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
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

trading_state make_market_state_with_low(stock::Symbol symbol, double low) {
  trading_state state{};
  aggregations aggr;
  window current{};
  current.candle.set_low(low);
  current.candle.set_close(low);
  aggr.one_minute.push_back(current);
  state.market.emplace(symbol, std::move(aggr));
  return state;
}

TEST(ConditionTest, DecisionMatchRejectsInvalidConstruction) {
  EXPECT_THROW(
      decision_match_condition(nullptr, decision_match_options{}),
      std::invalid_argument);

  const double nan_value = std::numeric_limits<double>::quiet_NaN();
  const double inf_value = std::numeric_limits<double>::infinity();

  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{.minimum_confidence = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{.minimum_confidence = -0.01}),
      std::invalid_argument);
  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{.maximum_confidence = inf_value}),
      std::invalid_argument);
  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{.maximum_confidence = 1.01}),
      std::invalid_argument);
  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{
              .minimum_confidence = 0.7, .maximum_confidence = 0.6}),
      std::invalid_argument);
  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          decision_match_options{
              .minimum_confidence = 0.5,
              .minimum_exclusive = true,
              .maximum_confidence = 0.5}),
      std::invalid_argument);
}

TEST(ConditionTest, DecisionMatchEmptyActionsMatchesAnyAction) {
  trading_state state{};
  for (action act :
       {action::NO_ACTION, action::HOLD, action::BUY, action::SELL}) {
    decision_match_condition matcher(
        std::make_unique<fake_analyzer>(
            decision{.act = act, .confidence = 0.5}),
        decision_match_options{});
    EXPECT_TRUE(matcher.evaluate(stock::AAPL, state));
  }
}

TEST(ConditionTest, DecisionMatchFiltersByActionList) {
  trading_state state{};
  auto source = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::NO_ACTION, .confidence = 0.9},
      {.act = action::HOLD, .confidence = 0.9},
      {.act = action::BUY, .confidence = 0.9},
      {.act = action::SELL, .confidence = 0.9},
  });
  decision_match_condition matcher(
      std::move(source),
      decision_match_options{.actions = {action::BUY, action::SELL}});

  EXPECT_FALSE(matcher.evaluate(stock::AAPL, state));
  EXPECT_FALSE(matcher.evaluate(stock::AAPL, state));
  EXPECT_TRUE(matcher.evaluate(stock::AAPL, state));
  EXPECT_TRUE(matcher.evaluate(stock::AAPL, state));
}

TEST(ConditionTest, DecisionMatchInclusiveAndExclusiveConfidenceBounds) {
  trading_state state{};

  // Inclusive lower bound [0.5, 0.8].
  decision_match_condition inclusive(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.49},
          {.act = action::BUY, .confidence = 0.5},
          {.act = action::BUY, .confidence = 0.8},
          {.act = action::BUY, .confidence = 0.81},
      }),
      decision_match_options{
          .actions = {action::BUY},
          .minimum_confidence = 0.5,
          .minimum_exclusive = false,
          .maximum_confidence = 0.8});

  EXPECT_FALSE(inclusive.evaluate(stock::NVDA, state));
  EXPECT_TRUE(inclusive.evaluate(stock::NVDA, state));
  EXPECT_TRUE(inclusive.evaluate(stock::NVDA, state));
  EXPECT_FALSE(inclusive.evaluate(stock::NVDA, state));

  // Exclusive lower bound (0.5, 0.8].
  decision_match_condition exclusive(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.5},
          {.act = action::BUY, .confidence = 0.5001},
          {.act = action::BUY, .confidence = 0.8},
          {.act = action::BUY, .confidence = 0.8001},
      }),
      decision_match_options{
          .actions = {action::BUY},
          .minimum_confidence = 0.5,
          .minimum_exclusive = true,
          .maximum_confidence = 0.8});

  EXPECT_FALSE(exclusive.evaluate(stock::NVDA, state));
  EXPECT_TRUE(exclusive.evaluate(stock::NVDA, state));
  EXPECT_TRUE(exclusive.evaluate(stock::NVDA, state));
  EXPECT_FALSE(exclusive.evaluate(stock::NVDA, state));
}

TEST(ConditionTest, DecisionMatchHandlesNanConfidenceCleanly) {
  trading_state state{};
  const double nan_value = std::numeric_limits<double>::quiet_NaN();

  decision_match_condition min_inclusive(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = nan_value}),
      decision_match_options{.minimum_confidence = 0.0});
  EXPECT_FALSE(min_inclusive.evaluate(stock::AAPL, state));

  decision_match_condition min_exclusive(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = nan_value}),
      decision_match_options{
          .minimum_confidence = 0.0, .minimum_exclusive = true});
  EXPECT_FALSE(min_exclusive.evaluate(stock::AAPL, state));

  decision_match_condition max_only(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = nan_value}),
      decision_match_options{.maximum_confidence = 1.0});
  EXPECT_FALSE(max_only.evaluate(stock::AAPL, state));

  decision_match_condition unbounded(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = nan_value}),
      decision_match_options{.actions = {action::BUY}});
  EXPECT_TRUE(unbounded.evaluate(stock::AAPL, state));
}

TEST(ConditionTest, StatePredicateCanBuyHandlesMissingEmptyAndFunds) {
  state_predicate_condition can_buy(Analyzer::Logical::Condition::CAN_BUY);

  // Missing market entry must return false without throwing.
  trading_state missing_market{};
  missing_market.available_funds = 1000.0;
  EXPECT_FALSE(can_buy.evaluate(stock::AAPL, missing_market));

  // Empty one_minute vector must return false without throwing out_of_range.
  trading_state empty_candles{};
  empty_candles.available_funds = 1000.0;
  empty_candles.market[stock::AAPL] = aggregations{};
  EXPECT_FALSE(can_buy.evaluate(stock::AAPL, empty_candles));

  // Funds less than or equal to candle low return false.
  trading_state insufficient_funds =
      make_market_state_with_low(stock::AAPL, 150.0);
  insufficient_funds.available_funds = 149.99;
  EXPECT_FALSE(can_buy.evaluate(stock::AAPL, insufficient_funds));

  insufficient_funds.available_funds = 150.0;
  EXPECT_FALSE(can_buy.evaluate(stock::AAPL, insufficient_funds));

  // Funds strictly greater than candle low return true.
  insufficient_funds.available_funds = 150.01;
  EXPECT_TRUE(can_buy.evaluate(stock::AAPL, insufficient_funds));
}

TEST(ConditionTest, StatePredicateCanSellChecksPositions) {
  state_predicate_condition can_sell(Analyzer::Logical::Condition::CAN_SELL);

  trading_state empty_state{};
  EXPECT_FALSE(can_sell.evaluate(stock::AAPL, empty_state));

  trading_state empty_positions{};
  empty_positions.positions.emplace(
      stock::AAPL, vector<trading_state::position>{});
  EXPECT_FALSE(can_sell.evaluate(stock::AAPL, empty_positions));

  trading_state held_positions{};
  held_positions.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  EXPECT_TRUE(can_sell.evaluate(stock::AAPL, held_positions));
  EXPECT_FALSE(can_sell.evaluate(stock::NVDA, held_positions));
}

TEST(ConditionTest, StatePredicateMarketOpenChecksMarketClock) {
  state_predicate_condition market_open(
      Analyzer::Logical::Condition::MARKET_OPEN);

  trading_state state{};
  state.time_now.store(make_market_time(9, 0));
  EXPECT_FALSE(market_open.evaluate(stock::AAPL, state));

  state.time_now.store(make_market_time(10, 30));
  EXPECT_TRUE(market_open.evaluate(stock::AAPL, state));

  state.time_now.store(make_market_time(16, 30));
  EXPECT_FALSE(market_open.evaluate(stock::AAPL, state));
}

TEST(ConditionTest, StatePredicateRejectsInvalidEnum) {
  EXPECT_THROW(
      state_predicate_condition(
          Analyzer::Logical::Condition::STATE_PREDICATE_UNSPECIFIED),
      std::invalid_argument);
  EXPECT_THROW(
      state_predicate_condition(
          static_cast<Analyzer::Logical::Condition::StatePredicate>(99)),
      std::invalid_argument);
}

TEST(ConditionTest, CombinatorsShortCircuitAndRejectInvalidChildren) {
  EXPECT_THROW(
      all_of_condition(std::vector<std::unique_ptr<condition>>{}),
      std::invalid_argument);
  EXPECT_THROW(
      any_of_condition(std::vector<std::unique_ptr<condition>>{}),
      std::invalid_argument);
  EXPECT_THROW(not_condition(nullptr), std::invalid_argument);

  std::vector<std::unique_ptr<condition>> null_list;
  null_list.push_back(nullptr);
  EXPECT_THROW(all_of_condition(std::move(null_list)), std::invalid_argument);

  trading_state state{};

  // AllOf short-circuits when first child returns false.
  fake_analyzer all_first_false(
      decision{.act = action::HOLD, .confidence = 1.0});
  fake_analyzer all_second_probe(
      decision{.act = action::BUY, .confidence = 1.0});
  std::vector<std::unique_ptr<condition>> all_children;
  all_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&all_first_false),
          decision_match_options{.actions = {action::BUY}}));
  all_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&all_second_probe),
          decision_match_options{.actions = {action::BUY}}));
  all_of_condition all_false(std::move(all_children));
  EXPECT_FALSE(all_false.evaluate(stock::AAPL, state));
  EXPECT_EQ(all_first_false.total_calls(), 1);
  EXPECT_EQ(all_second_probe.total_calls(), 0);

  // AllOf returns true when all children match.
  fake_analyzer all_first_true(decision{.act = action::BUY, .confidence = 1.0});
  fake_analyzer all_second_true(
      decision{.act = action::BUY, .confidence = 0.8});
  std::vector<std::unique_ptr<condition>> all_pass_children;
  all_pass_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&all_first_true),
          decision_match_options{.actions = {action::BUY}}));
  all_pass_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&all_second_true),
          decision_match_options{.actions = {action::BUY}}));
  all_of_condition all_true(std::move(all_pass_children));
  EXPECT_TRUE(all_true.evaluate(stock::AAPL, state));
  EXPECT_EQ(all_first_true.total_calls(), 1);
  EXPECT_EQ(all_second_true.total_calls(), 1);

  // AnyOf short-circuits when first child returns true.
  fake_analyzer any_first_true(decision{.act = action::BUY, .confidence = 1.0});
  fake_analyzer any_second_probe(
      decision{.act = action::BUY, .confidence = 1.0});
  std::vector<std::unique_ptr<condition>> any_children;
  any_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&any_first_true),
          decision_match_options{.actions = {action::BUY}}));
  any_children.push_back(
      std::make_unique<decision_match_condition>(
          std::make_unique<tracking_fake_analyzer>(&any_second_probe),
          decision_match_options{.actions = {action::BUY}}));
  any_of_condition any_true(std::move(any_children));
  EXPECT_TRUE(any_true.evaluate(stock::AAPL, state));
  EXPECT_EQ(any_first_true.total_calls(), 1);
  EXPECT_EQ(any_second_probe.total_calls(), 0);

  // Not inverts child condition.
  not_condition negated_true(
      std::make_unique<decision_match_condition>(
          std::make_unique<fake_analyzer>(
              decision{.act = action::BUY, .confidence = 1.0}),
          decision_match_options{.actions = {action::BUY}}));
  EXPECT_FALSE(negated_true.evaluate(stock::AAPL, state));

  not_condition negated_false(
      std::make_unique<decision_match_condition>(
          std::make_unique<fake_analyzer>(
              decision{.act = action::HOLD, .confidence = 1.0}),
          decision_match_options{.actions = {action::BUY}}));
  EXPECT_TRUE(negated_false.evaluate(stock::AAPL, state));
}

TEST(ConditionTest, BuildConditionFromProtoAndRejectsInvalidConfigs) {
  const analyzer_loader loader = [](const Analyzer& proto) {
    if (proto.type_case() == Analyzer::kNoop) {
      return std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.75});
    }
    return std::make_unique<fake_analyzer>(NO_ACTION);
  };

  EXPECT_THROW(
      (void)build_condition(Analyzer::Logical::Condition{}, analyzer_loader{}),
      std::invalid_argument);
  EXPECT_THROW(
      (void)build_condition(Analyzer::Logical::Condition{}, loader),
      std::invalid_argument);

  Analyzer::Logical::Condition missing_source;
  missing_source.mutable_decision()->add_actions(trading::BUY);
  EXPECT_THROW(
      (void)build_condition(missing_source, loader), std::invalid_argument);

  Analyzer::Logical::Condition empty_all_of;
  empty_all_of.mutable_all_of();
  EXPECT_THROW(
      (void)build_condition(empty_all_of, loader), std::invalid_argument);

  Analyzer::Logical::Condition empty_any_of;
  empty_any_of.mutable_any_of();
  EXPECT_THROW(
      (void)build_condition(empty_any_of, loader), std::invalid_argument);

  Analyzer::Logical::Condition empty_not;
  empty_not.mutable_not_();
  EXPECT_THROW((void)build_condition(empty_not, loader), std::invalid_argument);

  // Build AllOf(DecisionMatch(BUY >= 0.7), Not(CAN_SELL), MARKET_OPEN).
  Analyzer::Logical::Condition composite;
  Analyzer::Logical::Condition::Group* all_of = composite.mutable_all_of();

  Analyzer::Logical::Condition* decision_condition = all_of->add_conditions();
  decision_condition->mutable_decision()->mutable_source()->mutable_noop();
  decision_condition->mutable_decision()->add_actions(trading::BUY);
  decision_condition->mutable_decision()->set_minimum_confidence(0.7);
  decision_condition->mutable_decision()->set_maximum_confidence(0.8);

  Analyzer::Logical::Condition* not_selling = all_of->add_conditions();
  not_selling->mutable_not_()->set_state(
      Analyzer::Logical::Condition::CAN_SELL);

  Analyzer::Logical::Condition* open_condition = all_of->add_conditions();
  open_condition->set_state(Analyzer::Logical::Condition::MARKET_OPEN);

  std::unique_ptr<condition> built = build_condition(composite, loader);
  ASSERT_NE(built, nullptr);

  trading_state open_flat{};
  open_flat.time_now.store(make_market_time(11, 0));
  EXPECT_TRUE(built->evaluate(stock::AAPL, open_flat));

  // Holding shares flips Not(CAN_SELL) to false.
  open_flat.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 2});
  EXPECT_FALSE(built->evaluate(stock::AAPL, open_flat));

  EXPECT_THROW(
      decision_match_condition(
          std::make_unique<fake_analyzer>(),
          {.actions = {static_cast<action>(99)}}),
      std::invalid_argument);
}

} // namespace
} // namespace howling::logical
