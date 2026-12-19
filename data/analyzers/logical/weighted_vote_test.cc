#include "data/analyzers/logical/weighted_vote.h"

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
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

std::vector<weighted_vote_entry> make_entries(
    std::unique_ptr<analyzer> first,
    double first_weight,
    std::unique_ptr<analyzer> second = nullptr,
    double second_weight = 1.0) {
  std::vector<weighted_vote_entry> entries;
  entries.push_back({.child = std::move(first), .weight = first_weight});
  if (second) {
    entries.push_back({.child = std::move(second), .weight = second_weight});
  }
  return entries;
}

Candle make_candle(double close) {
  Candle candle;
  candle.set_open(close);
  candle.set_high(close);
  candle.set_low(close);
  candle.set_close(close);
  candle.set_volume(100);
  return candle;
}

TEST(WeightedVoteTest, RejectsInvalidOptions) {
  const double nan_value = std::numeric_limits<double>::quiet_NaN();
  const double inf_value = std::numeric_limits<double>::infinity();

  EXPECT_THROW(
      weighted_vote_analyzer(std::vector<weighted_vote_entry>{}),
      std::invalid_argument);

  EXPECT_THROW(
      weighted_vote_analyzer(make_entries(nullptr, 1.0)),
      std::invalid_argument);

  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 0.0)),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), -1.0)),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), nan_value)),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), inf_value)),
      std::invalid_argument);

  // Finite individual weights whose sum overflows to +infinity must fail.
  EXPECT_THROW(
      weighted_vote_analyzer(make_entries(
          std::make_unique<fake_analyzer>(),
          std::numeric_limits<double>::max(),
          std::make_unique<fake_analyzer>(),
          std::numeric_limits<double>::max())),
      std::invalid_argument);

  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.buy_threshold = -0.01}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.buy_threshold = 1.01}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.buy_threshold = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.buy_threshold = inf_value}),
      std::invalid_argument);

  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.sell_threshold = -0.01}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.sell_threshold = 1.01}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.sell_threshold = nan_value}),
      std::invalid_argument);
  EXPECT_THROW(
      weighted_vote_analyzer(
          make_entries(std::make_unique<fake_analyzer>(), 1.0),
          weighted_vote_options{.sell_threshold = inf_value}),
      std::invalid_argument);
}

TEST(WeightedVoteTest, BlendsWeightedBuyAndSellDecisions) {
  trading_state state{};

  // Weights: 3.0 (BUY 0.8), 1.0 (SELL 0.4), 1.0 (NO_ACTION 0.9).
  // Total weight = 5.0; directional_sum = 2.4 - 0.4 = 2.0; normalized = 0.4.
  std::vector<weighted_vote_entry> buy_entries;
  buy_entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::BUY, .confidence = 0.8}),
       .weight = 3.0});
  buy_entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::SELL, .confidence = 0.4}),
       .weight = 1.0});
  buy_entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::NO_ACTION, .confidence = 0.9}),
       .weight = 1.0});

  weighted_vote_analyzer buy_voter(
      std::move(buy_entries), weighted_vote_options{.buy_threshold = 0.4});
  const decision buy_result = buy_voter.analyze(stock::AAPL, state);
  EXPECT_EQ(buy_result.act, action::BUY);
  EXPECT_NEAR(buy_result.confidence, 0.4, 1e-12);

  // Net negative score emits SELL with positive magnitude confidence.
  // Weights: 1.0 (BUY 0.5), 3.0 (SELL 0.9).
  // Total weight = 4.0; directional_sum = 0.5 - 2.7 = -2.2; normalized = -0.55.
  std::vector<weighted_vote_entry> sell_entries;
  sell_entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::BUY, .confidence = 0.5}),
       .weight = 1.0});
  sell_entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::SELL, .confidence = 0.9}),
       .weight = 3.0});

  weighted_vote_analyzer sell_voter(std::move(sell_entries));
  const decision sell_result = sell_voter.analyze(stock::AAPL, state);
  EXPECT_EQ(sell_result.act, action::SELL);
  EXPECT_NEAR(sell_result.confidence, 0.55, 1e-12);
}

TEST(WeightedVoteTest, SanitizesOutOfRangeAndNonFiniteChildConfidences) {
  trading_state state{};

  // Confidence > 1.0 clamps to 1.0; negative/NaN/Inf confidences become 0.0.
  // Weights: 2.0 (BUY 2.5 -> 1.0), 1.0 (SELL -0.5 -> 0.0),
  // 1.0 (SELL NaN -> 0.0), 1.0 (SELL +Inf -> 0.0).
  // Total weight = 5.0; directional_sum = 2.0; normalized = 0.4.
  std::vector<weighted_vote_entry> entries;
  entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::BUY, .confidence = 2.5}),
       .weight = 2.0});
  entries.push_back(
      {.child = std::make_unique<fake_analyzer>(
           decision{.act = action::SELL, .confidence = -0.5}),
       .weight = 1.0});
  entries.push_back(
      {.child = std::make_unique<fake_analyzer>(decision{
           .act = action::SELL,
           .confidence = std::numeric_limits<double>::quiet_NaN()}),
       .weight = 1.0});
  entries.push_back(
      {.child = std::make_unique<fake_analyzer>(decision{
           .act = action::SELL,
           .confidence = std::numeric_limits<double>::infinity()}),
       .weight = 1.0});

  weighted_vote_analyzer voter(
      std::move(entries), weighted_vote_options{.buy_threshold = 0.4});
  const decision result = voter.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_NEAR(result.confidence, 0.4, 1e-12);
}

TEST(WeightedVoteTest, HoldDampeningDisabledVsEnabled) {
  trading_state state{};

  // Weights: 3.0 (BUY 1.0), 1.0 (HOLD 0.8). Total weight = 4.0.
  // Undampened normalized = 3.0 / 4.0 = 0.75.
  // Dampened normalized = 0.75 * (1.0 - 0.8 / 4.0) = 0.75 * 0.8 = 0.6.
  auto make_hold_scenario = [](bool hold_dampens, double buy_threshold) {
    std::vector<weighted_vote_entry> entries;
    entries.push_back(
        {.child = std::make_unique<fake_analyzer>(
             decision{.act = action::BUY, .confidence = 1.0}),
         .weight = 3.0});
    entries.push_back(
        {.child = std::make_unique<fake_analyzer>(
             decision{.act = action::HOLD, .confidence = 0.8}),
         .weight = 1.0});
    return weighted_vote_analyzer(
        std::move(entries),
        weighted_vote_options{
            .buy_threshold = buy_threshold, .hold_dampens = hold_dampens});
  };

  weighted_vote_analyzer undampened = make_hold_scenario(false, 0.7);
  const decision undampened_result = undampened.analyze(stock::AAPL, state);
  EXPECT_EQ(undampened_result.act, action::BUY);
  EXPECT_NEAR(undampened_result.confidence, 0.75, 1e-12);

  // With dampening enabled, 0.6 falls below buy_threshold 0.7 -> NO_ACTION.
  weighted_vote_analyzer dampened_blocked = make_hold_scenario(true, 0.7);
  const decision blocked_result = dampened_blocked.analyze(stock::AAPL, state);
  EXPECT_EQ(blocked_result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(blocked_result.confidence, 0.0);

  // With lower buy_threshold 0.5, dampened BUY passes with 0.6 confidence.
  weighted_vote_analyzer dampened_passing = make_hold_scenario(true, 0.5);
  const decision passing_result = dampened_passing.analyze(stock::AAPL, state);
  EXPECT_EQ(passing_result.act, action::BUY);
  EXPECT_NEAR(passing_result.confidence, 0.6, 1e-12);

  // All-HOLD entries produce NO_ACTION even with threshold 0.0.
  weighted_vote_analyzer all_hold(
      make_entries(
          std::make_unique<fake_analyzer>(
              decision{.act = action::HOLD, .confidence = 1.0}),
          1.0,
          std::make_unique<fake_analyzer>(
              decision{.act = action::HOLD, .confidence = 1.0}),
          2.0),
      weighted_vote_options{
          .buy_threshold = 0.0, .sell_threshold = 0.0, .hold_dampens = true});
  EXPECT_EQ(all_hold.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(WeightedVoteTest, ThresholdBoundariesAndNeutralTies) {
  trading_state state{};

  // Exact match on buy_threshold -> BUY; just below -> NO_ACTION.
  {
    weighted_vote_analyzer exact_buy(
        make_entries(
            std::make_unique<fake_analyzer>(
                decision{.act = action::BUY, .confidence = 0.6}),
            1.0),
        weighted_vote_options{.buy_threshold = 0.6});
    const decision result = exact_buy.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::BUY);
    EXPECT_DOUBLE_EQ(result.confidence, 0.6);

    weighted_vote_analyzer below_buy(
        make_entries(
            std::make_unique<fake_analyzer>(
                decision{.act = action::BUY, .confidence = 0.59}),
            1.0),
        weighted_vote_options{.buy_threshold = 0.6});
    EXPECT_EQ(below_buy.analyze(stock::AAPL, state).act, action::NO_ACTION);
  }

  // Exact match on sell_threshold -> SELL; just below -> NO_ACTION.
  {
    weighted_vote_analyzer exact_sell(
        make_entries(
            std::make_unique<fake_analyzer>(
                decision{.act = action::SELL, .confidence = 0.35}),
            1.0),
        weighted_vote_options{.sell_threshold = 0.35});
    const decision result = exact_sell.analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::SELL);
    EXPECT_DOUBLE_EQ(result.confidence, 0.35);

    weighted_vote_analyzer below_sell(
        make_entries(
            std::make_unique<fake_analyzer>(
                decision{.act = action::SELL, .confidence = 0.34}),
            1.0),
        weighted_vote_options{.sell_threshold = 0.35});
    EXPECT_EQ(below_sell.analyze(stock::AAPL, state).act, action::NO_ACTION);
  }

  // Neutral tie (normalized == 0.0) returns NO_ACTION even with 0.0
  // thresholds.
  weighted_vote_analyzer neutral_tie(
      make_entries(
          std::make_unique<fake_analyzer>(
              decision{.act = action::BUY, .confidence = 0.8}),
          2.0,
          std::make_unique<fake_analyzer>(
              decision{.act = action::SELL, .confidence = 0.4}),
          4.0),
      weighted_vote_options{.buy_threshold = 0.0, .sell_threshold = 0.0});
  const decision tie_result = neutral_tie.analyze(stock::AAPL, state);
  EXPECT_EQ(tie_result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(tie_result.confidence, 0.0);

  // Asymmetric thresholds: 0.3 BUY passes 0.25 buy_threshold; 0.3 SELL fails
  // 0.75 sell_threshold.
  auto first_child = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.3},
      {.act = action::SELL, .confidence = 0.3},
  });
  weighted_vote_analyzer asymmetric(
      make_entries(std::move(first_child), 1.0),
      weighted_vote_options{.buy_threshold = 0.25, .sell_threshold = 0.75});
  EXPECT_EQ(asymmetric.analyze(stock::AAPL, state).act, action::BUY);
  EXPECT_EQ(asymmetric.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(WeightedVoteTest, AlwaysEvaluatesAllEntriesEveryBar) {
  trading_state state{};

  auto first = std::make_unique<fake_analyzer>(
      decision{.act = action::BUY, .confidence = 1.0});
  auto second = std::make_unique<fake_analyzer>(
      decision{.act = action::HOLD, .confidence = 0.5});
  auto third = std::make_unique<fake_analyzer>(NO_ACTION);

  const fake_analyzer* first_ptr = first.get();
  const fake_analyzer* second_ptr = second.get();
  const fake_analyzer* third_ptr = third.get();

  std::vector<weighted_vote_entry> entries;
  entries.push_back({.child = std::move(first), .weight = 10.0});
  entries.push_back({.child = std::move(second), .weight = 1.0});
  entries.push_back({.child = std::move(third), .weight = 1.0});

  weighted_vote_analyzer voter(std::move(entries));
  voter.analyze(stock::AAPL, state);
  voter.analyze(stock::AAPL, state);
  voter.analyze(stock::NVDA, state);

  EXPECT_EQ(first_ptr->total_calls(), 3);
  EXPECT_EQ(second_ptr->total_calls(), 3);
  EXPECT_EQ(third_ptr->total_calls(), 3);
  EXPECT_EQ(first_ptr->call_count(stock::AAPL), 2);
  EXPECT_EQ(second_ptr->call_count(stock::AAPL), 2);
  EXPECT_EQ(third_ptr->call_count(stock::AAPL), 2);
  EXPECT_EQ(first_ptr->call_count(stock::NVDA), 1);
  EXPECT_EQ(second_ptr->call_count(stock::NVDA), 1);
  EXPECT_EQ(third_ptr->call_count(stock::NVDA), 1);
}

TEST(WeightedVoteTest, LoadLogicalAnalyzerAndLoadAnalyzerProtoWiring) {
  trading_state state{};
  add_next_minute(state.market[stock::AAPL], make_candle(101.0));
  state.positions[stock::AAPL].push_back(
      {.symbol = stock::AAPL, .price = 100.0, .quantity = 1});

  // 1. Direct load_logical_analyzer wiring with fake children.
  {
    Analyzer::Logical logical_proto;
    Analyzer::Logical::WeightedVote* vote =
        logical_proto.mutable_weighted_vote();
    Analyzer::Logical::WeightedVote::Entry* buy_entry = vote->add_entries();
    buy_entry->mutable_analyzer()->mutable_noop();
    buy_entry->set_weight(3.0);
    Analyzer::Logical::WeightedVote::Entry* hold_entry = vote->add_entries();
    hold_entry->mutable_analyzer()->mutable_howling();
    hold_entry->set_weight(1.0);
    vote->set_buy_threshold(0.6);
    vote->set_sell_threshold(0.8);
    vote->set_hold_dampens(true);

    int load_index = 0;
    std::unique_ptr<analyzer> loaded = load_logical_analyzer(
        logical_proto,
        [&](const Analyzer& child_proto) -> std::unique_ptr<analyzer> {
          ++load_index;
          if (child_proto.has_noop()) {
            return std::make_unique<fake_analyzer>(
                decision{.act = action::BUY, .confidence = 1.0});
          }
          return std::make_unique<fake_analyzer>(
              decision{.act = action::HOLD, .confidence = 0.8});
        });

    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(load_index, 2);
    // Normalized = (3.0 / 4.0) * (1.0 - 0.8 / 4.0) = 0.6 >= buy_threshold 0.6.
    const decision result = loaded->analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::BUY);
    EXPECT_NEAR(result.confidence, 0.6, 1e-12);
  }

  // 2. Missing entry analyzer throws even when called via
  // load_logical_analyzer.
  {
    Analyzer::Logical missing_child_proto;
    missing_child_proto.mutable_weighted_vote()->add_entries()->set_weight(1.0);
    EXPECT_THROW(
        (void)load_logical_analyzer(
            missing_child_proto,
            [](const Analyzer&) { return std::make_unique<fake_analyzer>(); }),
        std::invalid_argument);
  }

  // 3. Full load_analyzer(const Analyzer&) integration with default thresholds.
  {
    // Profit emits SELL with confidence 1.0 on profitable state (101 vs 100);
    // Noop emits NO_ACTION. Weights 3.0 and 1.0 -> normalized = -0.75 -> SELL.
    Analyzer proto;
    Analyzer::Logical::WeightedVote* vote =
        proto.mutable_logical()->mutable_weighted_vote();
    Analyzer::Logical::WeightedVote::Entry* profit_entry = vote->add_entries();
    profit_entry->mutable_analyzer()->mutable_profit();
    profit_entry->set_weight(3.0);
    Analyzer::Logical::WeightedVote::Entry* noop_entry = vote->add_entries();
    noop_entry->mutable_analyzer()->mutable_noop();
    noop_entry->set_weight(1.0);

    std::unique_ptr<analyzer> loaded = load_analyzer(proto);
    ASSERT_NE(loaded, nullptr);
    const decision result = loaded->analyze(stock::AAPL, state);
    EXPECT_EQ(result.act, action::SELL);
    EXPECT_NEAR(result.confidence, 0.75, 1e-12);
  }

  // 4. Full load_analyzer(const Analyzer&) rejects invalid WeightedVote protos.
  {
    Analyzer empty_vote;
    empty_vote.mutable_logical()->mutable_weighted_vote();
    EXPECT_THROW((void)load_analyzer(empty_vote), std::invalid_argument);

    Analyzer bad_weight;
    Analyzer::Logical::WeightedVote::Entry* entry =
        bad_weight.mutable_logical()->mutable_weighted_vote()->add_entries();
    entry->mutable_analyzer()->mutable_noop();
    entry->set_weight(0.0);
    EXPECT_THROW((void)load_analyzer(bad_weight), std::invalid_argument);

    Analyzer bad_threshold;
    Analyzer::Logical::WeightedVote* vote =
        bad_threshold.mutable_logical()->mutable_weighted_vote();
    Analyzer::Logical::WeightedVote::Entry* valid_entry = vote->add_entries();
    valid_entry->mutable_analyzer()->mutable_noop();
    valid_entry->set_weight(1.0);
    vote->set_buy_threshold(1.5);
    EXPECT_THROW((void)load_analyzer(bad_threshold), std::invalid_argument);
  }
}

} // namespace
} // namespace howling::logical
