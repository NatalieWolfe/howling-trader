#include "data/analyzers/logical/filter.h"

#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/analyzers/logical/load_logical_analyzer.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

TEST(FilterAnalyzerTest, RejectsInvalidOptions) {
  EXPECT_THROW(filter_analyzer(nullptr), std::invalid_argument);

  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.minimum_confidence = -0.1}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.minimum_confidence = 1.1}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{
              .minimum_confidence = std::numeric_limits<double>::quiet_NaN()}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{
              .minimum_confidence = std::numeric_limits<double>::infinity()}),
      std::invalid_argument);

  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.confidence_scale = 0.0}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.confidence_scale = -1.0}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{
              .confidence_scale = std::numeric_limits<double>::quiet_NaN()}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{
              .confidence_scale = std::numeric_limits<double>::infinity()}),
      std::invalid_argument);

  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.fallback_action = static_cast<action>(99)}),
      std::invalid_argument);
  EXPECT_THROW(
      filter_analyzer(
          std::make_unique<fake_analyzer>(),
          filter_options{.allow_actions = {static_cast<action>(99)}}),
      std::invalid_argument);
}

TEST(FilterAnalyzerTest, PassesThroughUnfilteredAndTicksChildEveryCall) {
  auto child = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.7},
      {.act = action::SELL, .confidence = 0.4},
      {.act = action::HOLD, .confidence = 0.9},
      NO_ACTION,
  });
  fake_analyzer* child_ptr = child.get();

  filter_analyzer filter(std::move(child));
  trading_state state{};

  const decision first = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(first.act, action::BUY);
  EXPECT_DOUBLE_EQ(first.confidence, 0.7);

  const decision second = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(second.act, action::SELL);
  EXPECT_DOUBLE_EQ(second.confidence, 0.4);

  const decision third = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(third.act, action::HOLD);
  EXPECT_DOUBLE_EQ(third.confidence, 0.9);

  const decision fourth = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(fourth.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(fourth.confidence, 0.0);

  EXPECT_EQ(child_ptr->total_calls(), 4);
}

TEST(FilterAnalyzerTest, FiltersDisallowedActionsToFallback) {
  auto child = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::HOLD, .confidence = 0.9},
      {.act = action::SELL, .confidence = 0.6},
      {.act = action::NO_ACTION, .confidence = 0.0},
  });
  fake_analyzer* child_ptr = child.get();

  filter_analyzer filter(
      std::move(child),
      filter_options{
          .allow_actions = {action::BUY, action::SELL},
          .fallback_action = action::HOLD,
      });
  trading_state state{};

  const decision buy_decision = filter.analyze(stock::NVDA, state);
  EXPECT_EQ(buy_decision.act, action::BUY);
  EXPECT_DOUBLE_EQ(buy_decision.confidence, 0.8);

  const decision rejected_hold = filter.analyze(stock::NVDA, state);
  EXPECT_EQ(rejected_hold.act, action::HOLD);
  EXPECT_DOUBLE_EQ(rejected_hold.confidence, 0.0);

  const decision sell_decision = filter.analyze(stock::NVDA, state);
  EXPECT_EQ(sell_decision.act, action::SELL);
  EXPECT_DOUBLE_EQ(sell_decision.confidence, 0.6);

  const decision rejected_noop = filter.analyze(stock::NVDA, state);
  EXPECT_EQ(rejected_noop.act, action::HOLD);
  EXPECT_DOUBLE_EQ(rejected_noop.confidence, 0.0);

  EXPECT_EQ(child_ptr->total_calls(), 4);
}

TEST(FilterAnalyzerTest, MinimumConfidenceInclusiveAndExclusive) {
  trading_state state{};

  filter_analyzer inclusive(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.5},
          {.act = action::BUY, .confidence = 0.49},
      }),
      filter_options{
          .minimum_confidence = 0.5,
          .minimum_exclusive = false,
          .fallback_action = action::HOLD,
      });

  const decision inclusive_boundary = inclusive.analyze(stock::AAPL, state);
  EXPECT_EQ(inclusive_boundary.act, action::BUY);
  EXPECT_DOUBLE_EQ(inclusive_boundary.confidence, 0.5);

  const decision inclusive_below = inclusive.analyze(stock::AAPL, state);
  EXPECT_EQ(inclusive_below.act, action::HOLD);
  EXPECT_DOUBLE_EQ(inclusive_below.confidence, 0.0);

  filter_analyzer exclusive(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.5},
          {.act = action::BUY, .confidence = 0.5001},
      }),
      filter_options{
          .minimum_confidence = 0.5,
          .minimum_exclusive = true,
          .fallback_action = action::NO_ACTION,
      });

  const decision exclusive_boundary = exclusive.analyze(stock::AAPL, state);
  EXPECT_EQ(exclusive_boundary.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(exclusive_boundary.confidence, 0.0);

  const decision exclusive_above = exclusive.analyze(stock::AAPL, state);
  EXPECT_EQ(exclusive_above.act, action::BUY);
  EXPECT_DOUBLE_EQ(exclusive_above.confidence, 0.5001);
}

TEST(FilterAnalyzerTest, RejectsNanConfidenceCleanly) {
  trading_state state{};
  const double nan = std::numeric_limits<double>::quiet_NaN();

  filter_analyzer inclusive_zero(
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = nan}),
      filter_options{
          .minimum_confidence = 0.0,
          .minimum_exclusive = false,
          .fallback_action = action::HOLD,
      });
  const decision inclusive_result = inclusive_zero.analyze(stock::AAPL, state);
  EXPECT_EQ(inclusive_result.act, action::HOLD);
  EXPECT_DOUBLE_EQ(inclusive_result.confidence, 0.0);

  filter_analyzer exclusive_zero(
      std::make_unique<fake_analyzer>(
          decision{.act = action::SELL, .confidence = nan}),
      filter_options{
          .minimum_confidence = 0.0,
          .minimum_exclusive = true,
          .fallback_action = action::NO_ACTION,
      });
  const decision exclusive_result = exclusive_zero.analyze(stock::AAPL, state);
  EXPECT_EQ(exclusive_result.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(exclusive_result.confidence, 0.0);
}

TEST(FilterAnalyzerTest, ScalesAndClampsConfidenceAfterThresholdCheck) {
  trading_state state{};
  filter_analyzer filter(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.4},
          {.act = action::BUY, .confidence = 0.6},
          {.act = action::SELL, .confidence = 0.9},
          {.act = action::HOLD, .confidence = -0.2},
      }),
      filter_options{
          .minimum_confidence = 0.5,
          .confidence_scale = 1.5,
      });

  // 0.4 fails minimum_confidence = 0.5 before scaling.
  const decision rejected = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(rejected.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(rejected.confidence, 0.0);

  // 0.6 * 1.5 = 0.9.
  const decision scaled = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(scaled.act, action::BUY);
  EXPECT_DOUBLE_EQ(scaled.confidence, 0.9);

  // 0.9 * 1.5 = 1.35 -> clamped to 1.0.
  const decision clamped_high = filter.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped_high.act, action::SELL);
  EXPECT_DOUBLE_EQ(clamped_high.confidence, 1.0);

  filter_analyzer negative_clamp(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = -0.2}),
      filter_options{.confidence_scale = 2.0});
  const decision clamped_low = negative_clamp.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped_low.act, action::HOLD);
  EXPECT_DOUBLE_EQ(clamped_low.confidence, 0.0);
}

TEST(FilterAnalyzerTest, LoadLogicalAnalyzerAndLoadAnalyzerProtoWiring) {
  Analyzer::Logical logical_proto;
  Analyzer::Logical::Filter* filter_proto = logical_proto.mutable_filter();
  filter_proto->mutable_child()->mutable_noop();
  filter_proto->add_allow_actions(trading::BUY);
  filter_proto->set_minimum_confidence(0.4);
  filter_proto->set_minimum_exclusive(true);
  filter_proto->set_confidence_scale(2.0);
  filter_proto->set_fallback_action(trading::HOLD);

  std::unique_ptr<analyzer> loaded = load_logical_analyzer(
      logical_proto, [](const Analyzer&) -> std::unique_ptr<analyzer> {
        return std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::BUY, .confidence = 0.4},
            {.act = action::SELL, .confidence = 0.9},
            {.act = action::BUY, .confidence = 0.45},
            {.act = action::BUY, .confidence = 0.8},
        });
      });
  ASSERT_NE(loaded, nullptr);

  trading_state state{};
  // 0.4 fails strict > 0.4 -> fallback HOLD with 0.0.
  const decision first = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(first.act, action::HOLD);
  EXPECT_DOUBLE_EQ(first.confidence, 0.0);

  // SELL not in allow_actions -> fallback HOLD with 0.0.
  const decision second = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(second.act, action::HOLD);
  EXPECT_DOUBLE_EQ(second.confidence, 0.0);

  // 0.45 passes > 0.4, scaled by 2.0 -> 0.9.
  const decision third = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(third.act, action::BUY);
  EXPECT_DOUBLE_EQ(third.confidence, 0.9);

  // 0.8 * 2.0 = 1.6 -> clamped to 1.0.
  const decision fourth = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(fourth.act, action::BUY);
  EXPECT_DOUBLE_EQ(fourth.confidence, 1.0);

  // Missing child throws std::invalid_argument.
  Analyzer::Logical missing_child;
  missing_child.mutable_filter();
  EXPECT_THROW(
      (void)load_logical_analyzer(
          missing_child,
          [](const Analyzer&) { return std::make_unique<fake_analyzer>(); }),
      std::invalid_argument);

  // Full load_analyzer(const Analyzer&) integration with LOGICAL Filter.
  Analyzer root_proto;
  root_proto.mutable_logical()->CopyFrom(logical_proto);
  std::unique_ptr<analyzer> full_loaded = load_analyzer(root_proto);
  ASSERT_NE(full_loaded, nullptr);
  const decision noop_filtered = full_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(noop_filtered.act, action::HOLD);
  EXPECT_DOUBLE_EQ(noop_filtered.confidence, 0.0);

  // Invalid scale in proto fails load_analyzer validation.
  Analyzer invalid_proto;
  invalid_proto.mutable_logical()
      ->mutable_filter()
      ->mutable_child()
      ->mutable_noop();
  invalid_proto.mutable_logical()->mutable_filter()->set_confidence_scale(0.0);
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);
}

TEST(FilterAnalyzerTest, RejectsNonFiniteChildConfidenceEvenWithoutMinimum) {
  trading_state state;
  filter_analyzer scaled_only(
      std::make_unique<fake_analyzer>(decision{
          .act = action::BUY,
          .confidence = std::numeric_limits<double>::quiet_NaN()}),
      {.confidence_scale = 2.0, .fallback_action = action::HOLD});
  const decision result = scaled_only.analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::HOLD);
  EXPECT_DOUBLE_EQ(result.confidence, 0.0);
}

} // namespace
} // namespace howling::logical
