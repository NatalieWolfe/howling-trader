#include "data/analyzers/logical/gate.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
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

using ::std::chrono::day;
using ::std::chrono::hours;
using ::std::chrono::minutes;
using ::std::chrono::month;
using ::std::chrono::sys_days;
using ::std::chrono::year;

constexpr double QUIET_NAN = std::numeric_limits<double>::quiet_NaN();
constexpr double POS_INF = std::numeric_limits<double>::infinity();
constexpr double NEG_INF = -std::numeric_limits<double>::infinity();

// Returns a trading state at the given market hour and minute.
trading_state make_market_state(int hour, int minute, bool holding_shares) {
  trading_state state{};
  state.time_now.store(
      sys_days{year{2026} / month{12} / day{10}} + hours{hour + 5} +
      minutes{minute});
  if (holding_shares) {
    state.positions[stock::AAPL].push_back(
        {.symbol = stock::AAPL, .price = 100.0, .quantity = 5});
  }
  return state;
}

TEST(GateAnalyzerTest, ValidatesConstructorArguments) {
  EXPECT_THROW(
      gate_analyzer(nullptr, std::make_unique<fake_analyzer>()),
      std::invalid_argument);
  EXPECT_THROW(
      gate_analyzer(std::make_unique<fake_analyzer>(), nullptr),
      std::invalid_argument);

  for (const double bad_threshold :
       {-0.01, 1.01, QUIET_NAN, POS_INF, NEG_INF}) {
    EXPECT_THROW(
        gate_analyzer(
            std::make_unique<fake_analyzer>(),
            std::make_unique<fake_analyzer>(),
            {.block_threshold = bad_threshold}),
        std::invalid_argument);
  }

  EXPECT_THROW(
      gate_analyzer(
          std::make_unique<fake_analyzer>(),
          std::make_unique<fake_analyzer>(),
          {.taper_mode = static_cast<gate_taper_mode>(99)}),
      std::invalid_argument);

  EXPECT_THROW(
      gate_analyzer(
          std::make_unique<fake_analyzer>(),
          std::make_unique<fake_analyzer>(),
          {.gated_actions = {static_cast<action>(99)}}),
      std::invalid_argument);

  EXPECT_NO_THROW(gate_analyzer(
      std::make_unique<fake_analyzer>(),
      std::make_unique<fake_analyzer>(),
      {.block_threshold = 0.0}));
  EXPECT_NO_THROW(gate_analyzer(
      std::make_unique<fake_analyzer>(),
      std::make_unique<fake_analyzer>(),
      {.block_threshold = 1.0}));
}

TEST(GateAnalyzerTest, NoneModeBlocksAtOrAboveBlockThreshold) {
  auto gate_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::HOLD, .confidence = 0.49},
      {.act = action::HOLD, .confidence = 0.50},
      {.act = action::HOLD, .confidence = 0.85},
      {.act = action::NO_ACTION, .confidence = 0.0},
      {.act = action::BUY, .confidence = 0.9},
      {.act = action::SELL, .confidence = 0.9},
  });
  auto target_ptr = std::make_unique<fake_analyzer>(
      decision{.act = action::BUY, .confidence = 0.75});
  const fake_analyzer* gate_raw = gate_ptr.get();
  const fake_analyzer* target_raw = target_ptr.get();

  gate_analyzer analyzer(std::move(gate_ptr), std::move(target_ptr));
  trading_state state{};

  // Below default block_threshold (0.5): passes target unchanged.
  const decision below = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(below.act, action::BUY);
  EXPECT_DOUBLE_EQ(below.confidence, 0.75);

  // At boundary (0.5): blocks with NO_ACTION.
  const decision at_boundary = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(at_boundary.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(at_boundary.confidence, 0.0);

  // Above threshold: blocks with NO_ACTION.
  const decision above = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(above.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(above.confidence, 0.0);

  // Non-HOLD gate actions (NO_ACTION, BUY, SELL without passthrough) pass.
  for (int i = 0; i < 3; ++i) {
    const decision non_hold = analyzer.analyze(stock::AAPL, state);
    EXPECT_EQ(non_hold.act, action::BUY);
    EXPECT_DOUBLE_EQ(non_hold.confidence, 0.75);
  }

  EXPECT_EQ(gate_raw->total_calls(), 6);
  EXPECT_EQ(target_raw->total_calls(), 6);
}

TEST(GateAnalyzerTest, NoneModeRespectsCustomBlockThresholdBoundaries) {
  trading_state state{};

  gate_analyzer zero_threshold(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.0}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::SELL, .confidence = 0.9}),
      {.block_threshold = 0.0});
  EXPECT_EQ(zero_threshold.analyze(stock::AAPL, state).act, action::NO_ACTION);

  gate_analyzer one_threshold_below(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.99}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::SELL, .confidence = 0.9}),
      {.block_threshold = 1.0});
  const decision allowed = one_threshold_below.analyze(stock::AAPL, state);
  EXPECT_EQ(allowed.act, action::SELL);
  EXPECT_DOUBLE_EQ(allowed.confidence, 0.9);

  gate_analyzer one_threshold_exact(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 1.0}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::SELL, .confidence = 0.9}),
      {.block_threshold = 1.0});
  EXPECT_EQ(
      one_threshold_exact.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(GateAnalyzerTest, LinearThresholdModeTapersAndBlocksEdgeCases) {
  auto gate_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::HOLD, .confidence = 0.0},
      {.act = action::HOLD, .confidence = 0.25},
      {.act = action::HOLD, .confidence = 0.75},
      {.act = action::HOLD, .confidence = 0.80},
      {.act = action::HOLD, .confidence = 1.0},
      {.act = action::HOLD, .confidence = 1.5},
      {.act = action::HOLD, .confidence = 0.0},
      {.act = action::HOLD, .confidence = -0.5},
  });
  auto target_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::BUY, .confidence = 0.75},
      {.act = action::SELL, .confidence = 0.75},
      {.act = action::BUY, .confidence = 0.60},
      {.act = action::BUY, .confidence = 1.0},
      {.act = action::BUY, .confidence = 1.0},
      {.act = action::BUY, .confidence = 0.0},
      {.act = action::BUY, .confidence = 1.4},
  });

  gate_analyzer analyzer(
      std::move(gate_ptr),
      std::move(target_ptr),
      {.taper_mode = gate_taper_mode::LINEAR_THRESHOLD});
  trading_state state{};

  // t = 0.0, c = 0.8 -> 0.8.
  const decision zero_gate = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(zero_gate.act, action::BUY);
  EXPECT_DOUBLE_EQ(zero_gate.confidence, 0.8);

  // t = 0.25, c = 0.75 -> (0.75 - 0.25) / (1.0 - 0.25) = 2/3.
  const decision tapered = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(tapered.act, action::BUY);
  EXPECT_NEAR(tapered.confidence, 2.0 / 3.0, 1e-12);

  // c == t (0.75 == 0.75) -> NO_ACTION.
  const decision equal_conf = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(equal_conf.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(equal_conf.confidence, 0.0);

  // c < t (0.60 < 0.80) -> NO_ACTION.
  const decision below_gate = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(below_gate.act, action::NO_ACTION);

  // t == 1.0 with c == 1.0 -> NO_ACTION (no division by zero).
  const decision full_gate = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(full_gate.act, action::NO_ACTION);

  // t > 1.0 clamped to 1.0 -> NO_ACTION.
  const decision clamped_full_gate = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped_full_gate.act, action::NO_ACTION);

  // c == 0.0, t == 0.0 (c <= t) -> NO_ACTION.
  const decision zero_target = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(zero_target.act, action::NO_ACTION);

  // Out-of-range inputs are clamped: t = -0.5 -> 0.0, c = 1.4 -> 1.0 => 1.0.
  const decision clamped = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped.act, action::BUY);
  EXPECT_DOUBLE_EQ(clamped.confidence, 1.0);
}

TEST(GateAnalyzerTest, MultiplicativeModeScalesAndBlocksAtZero) {
  auto gate_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::HOLD, .confidence = 0.0},
      {.act = action::HOLD, .confidence = 0.25},
      {.act = action::HOLD, .confidence = 1.0},
      {.act = action::HOLD, .confidence = 0.4},
      {.act = action::HOLD, .confidence = -0.2},
  });
  auto target_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::SELL, .confidence = 0.8},
      {.act = action::BUY, .confidence = 0.9},
      {.act = action::BUY, .confidence = 0.0},
      {.act = action::BUY, .confidence = 1.5},
  });

  gate_analyzer analyzer(
      std::move(gate_ptr),
      std::move(target_ptr),
      {.taper_mode = gate_taper_mode::MULTIPLICATIVE});
  trading_state state{};

  // t = 0.0, c = 0.8 -> 0.8.
  const decision unattenuated = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(unattenuated.act, action::BUY);
  EXPECT_DOUBLE_EQ(unattenuated.confidence, 0.8);

  // t = 0.25, c = 0.8 -> 0.8 * 0.75 = 0.6.
  const decision scaled = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(scaled.act, action::SELL);
  EXPECT_NEAR(scaled.confidence, 0.6, 1e-12);

  // t = 1.0 -> scaled == 0.0 -> NO_ACTION.
  const decision full_block = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(full_block.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(full_block.confidence, 0.0);

  // c = 0.0 -> scaled == 0.0 -> NO_ACTION.
  const decision zero_target = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(zero_target.act, action::NO_ACTION);

  // Clamped t = 0.0, c = 1.0 -> 1.0.
  const decision clamped = analyzer.analyze(stock::AAPL, state);
  EXPECT_EQ(clamped.act, action::BUY);
  EXPECT_DOUBLE_EQ(clamped.confidence, 1.0);
}

TEST(GateAnalyzerTest, GatedActionsFiltersDefaultAndCustomSets) {
  trading_state state{};

  // Default gated_actions is {BUY, SELL}: HOLD and NO_ACTION from target pass
  // through even when gate emits HOLD(1.0).
  gate_analyzer default_gated(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 1.0}),
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.9},
          {.act = action::SELL, .confidence = 0.9},
          {.act = action::HOLD, .confidence = 0.4},
          {.act = action::NO_ACTION, .confidence = 0.0},
      }));
  EXPECT_EQ(default_gated.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(default_gated.analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision target_hold = default_gated.analyze(stock::AAPL, state);
  EXPECT_EQ(target_hold.act, action::HOLD);
  EXPECT_DOUBLE_EQ(target_hold.confidence, 0.4);
  EXPECT_EQ(default_gated.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Custom gated_actions = {BUY}: BUY is tapered, SELL passes untouched.
  gate_analyzer buy_only_gated(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.9}),
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.9},
          {.act = action::SELL, .confidence = 0.65},
      }),
      {.gated_actions = {action::BUY},
       .taper_mode = gate_taper_mode::MULTIPLICATIVE});
  const decision buy_tapered = buy_only_gated.analyze(stock::AAPL, state);
  EXPECT_EQ(buy_tapered.act, action::BUY);
  EXPECT_NEAR(buy_tapered.confidence, 0.09, 1e-12);
  const decision sell_passthrough = buy_only_gated.analyze(stock::AAPL, state);
  EXPECT_EQ(sell_passthrough.act, action::SELL);
  EXPECT_DOUBLE_EQ(sell_passthrough.confidence, 0.65);

  // Empty gated_actions in C++ options also defaults to {BUY, SELL}.
  gate_analyzer empty_gated(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.9}),
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.9},
          {.act = action::SELL, .confidence = 0.9},
      }),
      {.gated_actions = {}});
  EXPECT_EQ(empty_gated.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(empty_gated.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(GateAnalyzerTest, PassthroughGateSellOverridesTargetWhileTickingTarget) {
  auto gate_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::SELL, .confidence = 0.85},
      {.act = action::HOLD, .confidence = 0.9},
      {.act = action::BUY, .confidence = 0.7},
  });
  auto target_ptr = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.95},
      {.act = action::BUY, .confidence = 0.95},
      {.act = action::NO_ACTION, .confidence = 0.0},
  });
  const fake_analyzer* gate_raw = gate_ptr.get();
  const fake_analyzer* target_raw = target_ptr.get();

  gate_analyzer analyzer(
      std::move(gate_ptr),
      std::move(target_ptr),
      {.passthrough_gate_sell = true});
  trading_state state{};

  // Gate SELL overrides target BUY, and target still ticked.
  const decision sell_override = analyzer.analyze(stock::NVDA, state);
  EXPECT_EQ(sell_override.act, action::SELL);
  EXPECT_DOUBLE_EQ(sell_override.confidence, 0.85);
  EXPECT_EQ(gate_raw->call_count(stock::NVDA), 1);
  EXPECT_EQ(target_raw->call_count(stock::NVDA), 1);

  // Gate HOLD vetoes target BUY; both still ticked.
  const decision vetoed = analyzer.analyze(stock::NVDA, state);
  EXPECT_EQ(vetoed.act, action::NO_ACTION);
  EXPECT_EQ(gate_raw->call_count(stock::NVDA), 2);
  EXPECT_EQ(target_raw->call_count(stock::NVDA), 2);

  // Gate BUY does not override; target NO_ACTION is returned.
  const decision third = analyzer.analyze(stock::NVDA, state);
  EXPECT_EQ(third.act, action::NO_ACTION);
  EXPECT_EQ(gate_raw->total_calls(), 3);
  EXPECT_EQ(target_raw->total_calls(), 3);
}

TEST(GateAnalyzerTest, LoadsFromProtoViaLoadAnalyzerAndLoadLogicalAnalyzer) {
  // End-to-end load_analyzer(proto) using MarketHours as gate and MarketHours
  // (closing sell) or Noop as target.
  Analyzer proto;
  Analyzer::Logical::Gate* gate = proto.mutable_logical()->mutable_gate();
  gate->mutable_gate()->mutable_market_hours();
  gate->mutable_target()->mutable_market_hours()->set_close_hour(13.0f);
  gate->add_gated_actions(trading::SELL);
  gate->set_taper_mode(Analyzer::Logical::Gate::LINEAR_THRESHOLD);
  gate->set_passthrough_gate_sell(true);

  std::unique_ptr<analyzer> loaded = load_analyzer(proto);
  ASSERT_NE(loaded, nullptr);

  // At 14:30 ET with shares: target emits SELL(1.0) (past close_hour 13.0),
  // gate emits HOLD(0.5) (mid-taper 14:00..15:00).
  // LINEAR_THRESHOLD: (1.0 - 0.5) / (1.0 - 0.5) = 1.0.
  const decision at_230pm = loaded->analyze(
      stock::AAPL, make_market_state(14, 30, /*holding_shares=*/true));
  EXPECT_EQ(at_230pm.act, action::SELL);
  EXPECT_NEAR(at_230pm.confidence, 1.0, 1e-9);

  // At 15:00 ET with shares: target emits SELL(1.0), gate emits HOLD(1.0) ->
  // blocked to NO_ACTION.
  const decision at_3pm = loaded->analyze(
      stock::AAPL, make_market_state(15, 0, /*holding_shares=*/true));
  EXPECT_EQ(at_3pm.act, action::NO_ACTION);

  // At 15:30 ET with shares: gate emits SELL(1.0) -> passthrough_gate_sell.
  const decision at_330pm = loaded->analyze(
      stock::AAPL, make_market_state(15, 30, /*holding_shares=*/true));
  EXPECT_EQ(at_330pm.act, action::SELL);
  EXPECT_DOUBLE_EQ(at_330pm.confidence, 1.0);

  // Default proto Gate (TAPER_MODE_UNSPECIFIED -> NONE, block_threshold 0.5,
  // gated_actions [BUY, SELL], passthrough_gate_sell false) via
  // load_logical_analyzer with fake_analyzer children.
  Analyzer::Logical logical_default;
  Analyzer::Logical::Gate* default_gate = logical_default.mutable_gate();
  default_gate->mutable_gate()->mutable_noop();
  default_gate->mutable_target()->mutable_howling();

  std::unique_ptr<analyzer> loaded_default = load_logical_analyzer(
      logical_default, [](const Analyzer& child) -> std::unique_ptr<analyzer> {
        if (child.has_noop()) {
          return std::make_unique<fake_analyzer>(std::vector<decision>{
              {.act = action::HOLD, .confidence = 0.4},
              {.act = action::HOLD, .confidence = 0.5},
              {.act = action::SELL, .confidence = 0.9},
          });
        }
        return std::make_unique<fake_analyzer>(
            decision{.act = action::BUY, .confidence = 0.8});
      });
  ASSERT_NE(loaded_default, nullptr);

  trading_state state{};
  EXPECT_EQ(loaded_default->analyze(stock::AAPL, state).act, action::BUY);
  EXPECT_EQ(loaded_default->analyze(stock::AAPL, state).act, action::NO_ACTION);
  // passthrough_gate_sell defaults to false, so gate SELL lets target BUY pass.
  EXPECT_EQ(loaded_default->analyze(stock::AAPL, state).act, action::BUY);

  // Invalid proto throws std::invalid_argument from load_analyzer.
  Analyzer invalid_proto;
  invalid_proto.mutable_logical()
      ->mutable_gate()
      ->mutable_gate()
      ->mutable_noop();
  EXPECT_THROW((void)load_analyzer(invalid_proto), std::invalid_argument);

  // Multiplicative mode and custom block_threshold wiring via proto.
  Analyzer::Logical logical_multiplicative;
  Analyzer::Logical::Gate* multiplicative_gate =
      logical_multiplicative.mutable_gate();
  multiplicative_gate->mutable_gate()->mutable_noop();
  multiplicative_gate->mutable_target()->mutable_howling();
  multiplicative_gate->set_taper_mode(Analyzer::Logical::Gate::MULTIPLICATIVE);
  multiplicative_gate->set_block_threshold(0.8);

  std::unique_ptr<analyzer> loaded_multiplicative = load_logical_analyzer(
      logical_multiplicative,
      [](const Analyzer& child) -> std::unique_ptr<analyzer> {
        if (child.has_noop()) {
          return std::make_unique<fake_analyzer>(
              decision{.act = action::HOLD, .confidence = 0.25});
        }
        return std::make_unique<fake_analyzer>(
            decision{.act = action::BUY, .confidence = 0.8});
      });
  const decision multiplicative_result =
      loaded_multiplicative->analyze(stock::AAPL, state);
  EXPECT_EQ(multiplicative_result.act, action::BUY);
  EXPECT_NEAR(multiplicative_result.confidence, 0.6, 1e-12);

  Analyzer::Logical logical_custom_block;
  Analyzer::Logical::Gate* custom_block_gate =
      logical_custom_block.mutable_gate();
  custom_block_gate->mutable_gate()->mutable_noop();
  custom_block_gate->mutable_target()->mutable_howling();
  custom_block_gate->set_taper_mode(Analyzer::Logical::Gate::NO_TAPER);
  custom_block_gate->set_block_threshold(0.8);

  std::unique_ptr<analyzer> loaded_custom_block = load_logical_analyzer(
      logical_custom_block,
      [](const Analyzer& child) -> std::unique_ptr<analyzer> {
        if (child.has_noop()) {
          return std::make_unique<fake_analyzer>(std::vector<decision>{
              {.act = action::HOLD, .confidence = 0.75},
              {.act = action::HOLD, .confidence = 0.80},
          });
        }
        return std::make_unique<fake_analyzer>(
            decision{.act = action::BUY, .confidence = 0.8});
      });
  EXPECT_EQ(loaded_custom_block->analyze(stock::AAPL, state).act, action::BUY);
  EXPECT_EQ(
      loaded_custom_block->analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(GateAnalyzerTest, LoadLogicalAnalyzerRejectsInvalidGateProto) {
  auto dummy_loader = [](const Analyzer&) -> std::unique_ptr<analyzer> {
    return std::make_unique<fake_analyzer>();
  };

  Analyzer::Logical missing_gate;
  missing_gate.mutable_gate()->mutable_target()->mutable_noop();
  EXPECT_THROW(
      (void)load_logical_analyzer(missing_gate, dummy_loader),
      std::invalid_argument);

  Analyzer::Logical missing_target;
  missing_target.mutable_gate()->mutable_gate()->mutable_noop();
  EXPECT_THROW(
      (void)load_logical_analyzer(missing_target, dummy_loader),
      std::invalid_argument);

  Analyzer::Logical unknown_taper;
  unknown_taper.mutable_gate()->mutable_gate()->mutable_noop();
  unknown_taper.mutable_gate()->mutable_target()->mutable_noop();
  unknown_taper.mutable_gate()->set_taper_mode(
      static_cast<Analyzer::Logical::Gate::TaperMode>(99));
  EXPECT_THROW(
      (void)load_logical_analyzer(unknown_taper, dummy_loader),
      std::invalid_argument);
}

TEST(GateAnalyzerTest, SanitizesNonFiniteChildConfidence) {
  trading_state state{};
  gate_analyzer none_nan_gate(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = QUIET_NAN}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.8}),
      {.taper_mode = gate_taper_mode::NO_TAPER});
  const decision none_result = none_nan_gate.analyze(stock::AAPL, state);
  EXPECT_EQ(none_result.act, action::NO_ACTION);
  EXPECT_TRUE(std::isfinite(none_result.confidence));

  gate_analyzer linear_nan_gate(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = QUIET_NAN}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.8}),
      {.taper_mode = gate_taper_mode::LINEAR_THRESHOLD});
  const decision linear_result = linear_nan_gate.analyze(stock::AAPL, state);
  EXPECT_EQ(linear_result.act, action::NO_ACTION);
  EXPECT_TRUE(std::isfinite(linear_result.confidence));

  gate_analyzer multiplicative_nan_gate(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = QUIET_NAN}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = 0.8}),
      {.taper_mode = gate_taper_mode::MULTIPLICATIVE});
  const decision multiplicative_result =
      multiplicative_nan_gate.analyze(stock::AAPL, state);
  EXPECT_EQ(multiplicative_result.act, action::NO_ACTION);
  EXPECT_TRUE(std::isfinite(multiplicative_result.confidence));

  gate_analyzer nan_target_gate(
      std::make_unique<fake_analyzer>(
          decision{.act = action::HOLD, .confidence = 0.1}),
      std::make_unique<fake_analyzer>(
          decision{.act = action::BUY, .confidence = QUIET_NAN}),
      {.taper_mode = gate_taper_mode::NO_TAPER, .block_threshold = 0.5});
  const decision target_result = nan_target_gate.analyze(stock::AAPL, state);
  EXPECT_EQ(target_result.act, action::NO_ACTION);
  EXPECT_TRUE(std::isfinite(target_result.confidence));
}

} // namespace
} // namespace howling::logical
