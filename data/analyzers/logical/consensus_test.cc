#include "data/analyzers/logical/consensus.h"

#include <chrono>
#include <cmath>
#include <initializer_list>
#include <limits>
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

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::year;

std::vector<std::unique_ptr<analyzer>>
make_fixed_children(std::initializer_list<decision> decisions) {
  std::vector<std::unique_ptr<analyzer>> children;
  children.reserve(decisions.size());
  for (const decision& entry : decisions) {
    children.push_back(std::make_unique<fake_analyzer>(entry));
  }
  return children;
}

TEST(ConsensusAnalyzerTest, RejectsInvalidConfiguration) {
  std::vector<std::unique_ptr<analyzer>> empty_children;
  EXPECT_THROW(
      consensus_analyzer(std::move(empty_children)), std::invalid_argument);

  std::vector<std::unique_ptr<analyzer>> with_null;
  with_null.push_back(std::make_unique<fake_analyzer>(NO_ACTION));
  with_null.push_back(nullptr);
  EXPECT_THROW(consensus_analyzer(std::move(with_null)), std::invalid_argument);

  EXPECT_THROW(
      consensus_analyzer(
          make_fixed_children({NO_ACTION, NO_ACTION}),
          {.minimum_agreement = -1}),
      std::invalid_argument);

  EXPECT_THROW(
      consensus_analyzer(
          make_fixed_children({NO_ACTION, NO_ACTION}),
          {.minimum_agreement = 3}),
      std::invalid_argument);

  EXPECT_THROW(
      consensus_analyzer(
          make_fixed_children({NO_ACTION}),
          {.aggregation = static_cast<aggregation_method>(99)}),
      std::invalid_argument);
}

TEST(ConsensusAnalyzerTest, DefaultsMinimumAgreementToAllChildren) {
  consensus_analyzer unanimous(make_fixed_children({
      {.act = action::BUY, .confidence = 0.6},
      {.act = action::BUY, .confidence = 0.8},
      NO_ACTION,
  }));
  const trading_state state{};
  EXPECT_EQ(unanimous.analyze(stock::AAPL, state).act, action::NO_ACTION);

  consensus_analyzer all_buy(make_fixed_children({
      {.act = action::BUY, .confidence = 0.6},
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::BUY, .confidence = 1.0},
  }));
  const decision result = all_buy.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.8);
}

TEST(ConsensusAnalyzerTest, AlwaysEvaluatesAllChildrenEvenWhenHoldVetoes) {
  auto first_owned = std::make_unique<fake_analyzer>(
      decision{.act = action::HOLD, .confidence = 0.9});
  auto second_owned = std::make_unique<fake_analyzer>(
      decision{.act = action::BUY, .confidence = 0.8});
  auto third_owned = std::make_unique<fake_analyzer>(
      decision{.act = action::BUY, .confidence = 0.7});

  fake_analyzer* first = first_owned.get();
  fake_analyzer* second = second_owned.get();
  fake_analyzer* third = third_owned.get();

  std::vector<std::unique_ptr<analyzer>> children;
  children.push_back(std::move(first_owned));
  children.push_back(std::move(second_owned));
  children.push_back(std::move(third_owned));

  consensus_analyzer consensus(
      std::move(children), {.minimum_agreement = 2, .obey_hold = true});
  const trading_state state{};

  // First child returns HOLD, vetoing the 2 BUY votes, yet all children run.
  const decision bar1 = consensus.analyze(stock::AAPL, state);
  EXPECT_EQ(bar1.act, action::NO_ACTION);
  EXPECT_EQ(first->total_calls(), 1);
  EXPECT_EQ(second->total_calls(), 1);
  EXPECT_EQ(third->total_calls(), 1);

  // Once the HOLD veto clears, BUY succeeds immediately without cold children.
  first->set_decision(NO_ACTION);
  const decision bar2 = consensus.analyze(stock::AAPL, state);
  EXPECT_EQ(bar2.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar2.confidence, 0.75);
  EXPECT_EQ(first->total_calls(), 2);
  EXPECT_EQ(second->total_calls(), 2);
  EXPECT_EQ(third->total_calls(), 2);
}

TEST(ConsensusAnalyzerTest, DefaultObeyHoldFalseLetsHoldVoteWithoutVetoing) {
  const trading_state state{};

  // 2 BUY vs 1 HOLD with obey_hold = false -> BUY wins.
  consensus_analyzer buy_wins(
      make_fixed_children({
          {.act = action::HOLD, .confidence = 0.9},
          {.act = action::BUY, .confidence = 0.6},
          {.act = action::BUY, .confidence = 0.8},
      }),
      {.minimum_agreement = 2, .obey_hold = false});
  const decision buy_decision = buy_wins.analyze(stock::AAPL, state);
  EXPECT_EQ(buy_decision.act, action::BUY);
  EXPECT_DOUBLE_EQ(buy_decision.confidence, 0.7);

  // 2 HOLD vs 1 BUY with obey_hold = false -> HOLD wins as a voting action.
  consensus_analyzer hold_wins(
      make_fixed_children({
          {.act = action::HOLD, .confidence = 0.4},
          {.act = action::HOLD, .confidence = 0.8},
          {.act = action::BUY, .confidence = 0.95},
      }),
      {.minimum_agreement = 2, .obey_hold = false});
  const decision hold_decision = hold_wins.analyze(stock::AAPL, state);
  EXPECT_EQ(hold_decision.act, action::HOLD);
  EXPECT_DOUBLE_EQ(hold_decision.confidence, 0.6);
}

TEST(ConsensusAnalyzerTest, NoActionNeverVotesAndTiesReturnNoAction) {
  const trading_state state{};

  // NO_ACTION does not vote: 1 BUY + 2 NO_ACTION with minimum_agreement = 1.
  consensus_analyzer single_vote(
      make_fixed_children({
          NO_ACTION,
          {.act = action::BUY, .confidence = 0.5},
          NO_ACTION,
      }),
      {.minimum_agreement = 1});
  const decision single_result = single_vote.analyze(stock::AAPL, state);
  EXPECT_EQ(single_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(single_result.confidence, 0.5);

  // All NO_ACTION returns NO_ACTION even with minimum_agreement = 1.
  consensus_analyzer all_silent(
      make_fixed_children({NO_ACTION, NO_ACTION}), {.minimum_agreement = 1});
  EXPECT_EQ(all_silent.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // 1 BUY vs 1 SELL tie returns NO_ACTION.
  consensus_analyzer buy_sell_tie(
      make_fixed_children({
          {.act = action::BUY, .confidence = 0.9},
          {.act = action::SELL, .confidence = 0.8},
      }),
      {.minimum_agreement = 1});
  EXPECT_EQ(buy_sell_tie.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // 2 BUY vs 2 HOLD vs 1 SELL tie for highest vote returns NO_ACTION.
  consensus_analyzer buy_hold_tie(
      make_fixed_children({
          {.act = action::BUY, .confidence = 0.7},
          {.act = action::BUY, .confidence = 0.9},
          {.act = action::HOLD, .confidence = 0.5},
          {.act = action::HOLD, .confidence = 0.6},
          {.act = action::SELL, .confidence = 1.0},
      }),
      {.minimum_agreement = 2, .obey_hold = false});
  EXPECT_EQ(buy_hold_tie.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(ConsensusAnalyzerTest, AggregatesConfidenceAndClampsToUnitInterval) {
  const trading_state state{};
  // Dissenter SELL(0.99) must not affect BUY's aggregated confidence.
  auto make_votes = []() {
    return make_fixed_children({
        {.act = action::BUY, .confidence = 0.4},
        {.act = action::BUY, .confidence = 0.8},
        {.act = action::SELL, .confidence = 0.99},
    });
  };

  consensus_analyzer min_consensus(
      make_votes(),
      {.minimum_agreement = 2, .aggregation = aggregation_method::MINIMUM});
  const decision min_result = min_consensus.analyze(stock::AAPL, state);
  EXPECT_EQ(min_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(min_result.confidence, 0.4);

  consensus_analyzer mean_consensus(
      make_votes(),
      {.minimum_agreement = 2, .aggregation = aggregation_method::MEAN});
  const decision mean_result = mean_consensus.analyze(stock::AAPL, state);
  EXPECT_EQ(mean_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(mean_result.confidence, 0.6);

  consensus_analyzer max_consensus(
      make_votes(),
      {.minimum_agreement = 2, .aggregation = aggregation_method::MAXIMUM});
  const decision max_result = max_consensus.analyze(stock::AAPL, state);
  EXPECT_EQ(max_result.act, action::BUY);
  EXPECT_DOUBLE_EQ(max_result.confidence, 0.8);

  // Clamps out-of-range confidences to [0.0, 1.0].
  consensus_analyzer clamp_high(
      make_fixed_children({
          {.act = action::SELL, .confidence = 0.9},
          {.act = action::SELL, .confidence = 1.5},
      }),
      {.minimum_agreement = 2, .aggregation = aggregation_method::MEAN});
  const decision high_result = clamp_high.analyze(stock::AAPL, state);
  EXPECT_EQ(high_result.act, action::SELL);
  EXPECT_DOUBLE_EQ(high_result.confidence, 1.0);

  consensus_analyzer clamp_low(
      make_fixed_children({
          {.act = action::SELL, .confidence = -0.5},
          {.act = action::SELL, .confidence = 0.1},
      }),
      {.minimum_agreement = 2, .aggregation = aggregation_method::MINIMUM});
  const decision low_result = clamp_low.analyze(stock::AAPL, state);
  EXPECT_EQ(low_result.act, action::SELL);
  EXPECT_DOUBLE_EQ(low_result.confidence, 0.0);
}

TEST(ConsensusAnalyzerTest, LoadAnalyzerSupportsConsensusProto) {
  // Build state during pre-market (09:00 ET -> market_hours emits HOLD 1.0)
  // while holding a profitable position (profit emits SELL).
  trading_state state{};
  state.time_now.store(
      sys_days{year{2026} / month{12} / day{10}} + hours{9 + 5} + minutes{0});
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});
  Candle candle;
  candle.set_close(102.0);
  state.market[stock::AAPL].one_minute.push_back({.candle = candle});

  // With obey_hold unset (defaults to false) and minimum_agreement = 2,
  // 2 profit children give SELL 2 votes vs market_hours HOLD 1 -> SELL.
  Analyzer proto_obey_hold_default;
  Analyzer::Logical::Consensus* consensus_default =
      proto_obey_hold_default.mutable_logical()->mutable_consensus();
  consensus_default->add_children()->mutable_market_hours();
  consensus_default->add_children()->mutable_profit();
  consensus_default->add_children()->mutable_profit();
  consensus_default->set_minimum_agreement(2);
  consensus_default->set_confidence_aggregation(Analyzer::Logical::MINIMUM);

  std::unique_ptr<analyzer> loaded_default =
      load_analyzer(proto_obey_hold_default);
  ASSERT_NE(loaded_default, nullptr);
  EXPECT_EQ(loaded_default->analyze(stock::AAPL, state).act, action::SELL);

  // Setting obey_hold = true causes market_hours (HOLD) to veto SELL.
  Analyzer proto_veto = proto_obey_hold_default;
  proto_veto.mutable_logical()->mutable_consensus()->set_obey_hold(true);
  std::unique_ptr<analyzer> loaded_veto = load_analyzer(proto_veto);
  ASSERT_NE(loaded_veto, nullptr);
  EXPECT_EQ(loaded_veto->analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Invalid proto throws std::invalid_argument.
  Analyzer invalid_proto;
  invalid_proto.mutable_logical()->mutable_consensus();
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);
}

TEST(
    ConsensusAnalyzerTest, SanitizesNonFiniteChildConfidenceDeterministically) {
  const double quiet_nan = std::numeric_limits<double>::quiet_NaN();
  trading_state state{};

  for (const aggregation_method aggregation : {
           aggregation_method::MINIMUM,
           aggregation_method::MEAN,
           aggregation_method::MAXIMUM,
       }) {
    consensus_analyzer nan_first(
        make_fixed_children({
            {.act = action::BUY, .confidence = quiet_nan},
            {.act = action::BUY, .confidence = 0.8},
        }),
        {.minimum_agreement = 2, .aggregation = aggregation});
    consensus_analyzer nan_second(
        make_fixed_children({
            {.act = action::BUY, .confidence = 0.8},
            {.act = action::BUY, .confidence = quiet_nan},
        }),
        {.minimum_agreement = 2, .aggregation = aggregation});

    const decision first_result = nan_first.analyze(stock::AAPL, state);
    const decision second_result = nan_second.analyze(stock::AAPL, state);
    EXPECT_EQ(first_result.act, action::BUY);
    EXPECT_EQ(second_result.act, action::BUY);
    EXPECT_TRUE(std::isfinite(first_result.confidence));
    EXPECT_TRUE(std::isfinite(second_result.confidence));
    EXPECT_DOUBLE_EQ(first_result.confidence, second_result.confidence);
  }
}

} // namespace
} // namespace howling::logical
