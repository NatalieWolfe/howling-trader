#include "data/analyzers/logical/window.h"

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
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

TEST(WindowAnalyzerTest, RejectsInvalidOptions) {
  EXPECT_THROW(
      window_analyzer(nullptr, window_options{.size = 3}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(), window_options{.size = 0}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(), window_options{.size = -5}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(), window_options{.size = 10001}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(),
          window_options{.size = 3, .minimum_samples = -1}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(),
          window_options{.size = 3, .minimum_samples = 4}),
      std::invalid_argument);
  EXPECT_THROW(
      window_analyzer(
          std::make_unique<fake_analyzer>(),
          window_options{.size = 3, .mode = static_cast<window_mode>(99)}),
      std::invalid_argument);
}

TEST(WindowAnalyzerTest, WarmupRespectsMinimumSamplesAndDefaultsToSize) {
  trading_state state{};

  auto default_child = std::make_unique<fake_analyzer>(std::vector<decision>{
      {.act = action::BUY, .confidence = 0.6},
      {.act = action::BUY, .confidence = 0.8},
      {.act = action::BUY, .confidence = 1.0},
  });
  fake_analyzer* default_child_ptr = default_child.get();

  window_analyzer default_min(
      std::move(default_child), window_options{.size = 3});
  EXPECT_EQ(default_min.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(default_min.analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision third = default_min.analyze(stock::AAPL, state);
  EXPECT_EQ(third.act, action::BUY);
  EXPECT_DOUBLE_EQ(third.confidence, 0.8);
  EXPECT_EQ(default_child_ptr->total_calls(), 3);

  window_analyzer partial_warmup(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::SELL, .confidence = 0.4},
          {.act = action::SELL, .confidence = 0.8},
      }),
      window_options{.size = 4, .minimum_samples = 2});
  EXPECT_EQ(partial_warmup.analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision second = partial_warmup.analyze(stock::AAPL, state);
  EXPECT_EQ(second.act, action::SELL);
  EXPECT_DOUBLE_EQ(second.confidence, 0.6);
}

TEST(
    WindowAnalyzerTest, TopMeanConfidenceModeHandlesWinnersTiesNoActionAndNan) {
  trading_state state{};

  // Window size 4: NO_ACTION never votes even with non-zero confidence.
  window_analyzer window(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.6},
          {.act = action::NO_ACTION, .confidence = 0.99},
          {.act = action::SELL, .confidence = 0.7},
          {.act = action::BUY, .confidence = 1.0},
          // Bar 5 evicts BUY(0.6): window has [NO_ACTION, SELL(0.7), BUY(1.0),
          // SELL(0.9)] -> SELL mean = 0.8, BUY mean = 1.0 -> BUY(1.0).
          {.act = action::SELL, .confidence = 0.9},
          // Bar 6 evicts NO_ACTION: window has [SELL(0.7), BUY(1.0), SELL(0.9),
          // HOLD(0.8)] -> SELL mean = 0.8, HOLD mean = 0.8, BUY mean = 1.0.
          {.act = action::HOLD, .confidence = 0.8},
          // Bar 7 evicts SELL(0.7): window has [BUY(1.0), SELL(0.9), HOLD(0.8),
          // SELL(0.7)] -> SELL mean = 0.8, HOLD mean = 0.8, BUY mean = 1.0.
          {.act = action::SELL, .confidence = 0.7},
          // Bar 8 evicts BUY(1.0): window has [SELL(0.9), HOLD(0.8), SELL(0.7),
          // HOLD(0.8)] -> SELL mean = 0.8, HOLD mean = 0.8 -> tie -> NO_ACTION.
          {.act = action::HOLD, .confidence = 0.8},
      }),
      window_options{
          .size = 4,
          .minimum_samples = 4,
          .mode = window_mode::TOP_MEAN_CONFIDENCE,
      });

  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Bar 4: BUY mean = (0.6 + 1.0) / 2 = 0.8 > SELL(0.7).
  const decision bar4 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar4.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar4.confidence, 0.8);

  const decision bar5 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar5.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar5.confidence, 1.0);

  const decision bar6 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar6.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar6.confidence, 1.0);

  const decision bar7 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar7.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar7.confidence, 1.0);

  // Bar 8: SELL mean 0.8 ties HOLD mean 0.8 -> NO_ACTION.
  const decision bar8 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar8.act, action::NO_ACTION);
  EXPECT_DOUBLE_EQ(bar8.confidence, 0.0);

  // All NO_ACTION returns NO_ACTION.
  window_analyzer all_noop(
      std::make_unique<fake_analyzer>(
          decision{.act = action::NO_ACTION, .confidence = 0.9}),
      window_options{.size = 2, .mode = window_mode::TOP_MEAN_CONFIDENCE});
  EXPECT_EQ(all_noop.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(all_noop.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Sole active action with 0.0 confidence wins; NaN confidence returns
  // NO_ACTION.
  window_analyzer zero_and_nan(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.0},
          NO_ACTION,
          {.act = action::BUY,
           .confidence = std::numeric_limits<double>::quiet_NaN()},
      }),
      window_options{.size = 2, .mode = window_mode::TOP_MEAN_CONFIDENCE});
  EXPECT_EQ(zero_and_nan.analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision zero_win = zero_and_nan.analyze(stock::AAPL, state);
  EXPECT_EQ(zero_win.act, action::BUY);
  EXPECT_DOUBLE_EQ(zero_win.confidence, 0.0);
  EXPECT_EQ(zero_and_nan.analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Out-of-range or infinite confidences fail closed across modes even when a
  // mean across samples would otherwise fall in [0.0, 1.0].
  for (const window_mode mode : {
           window_mode::TOP_MEAN_CONFIDENCE,
           window_mode::MAJORITY_VOTE,
           window_mode::ALL_AGREE,
           window_mode::CONSECUTIVE,
       }) {
    window_analyzer invalid_confidences(
        std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::BUY, .confidence = 1.0},
            {.act = action::BUY, .confidence = -0.5},
            {.act = action::BUY, .confidence = 1.5},
            {.act = action::BUY,
             .confidence = std::numeric_limits<double>::infinity()},
        }),
        window_options{.size = 2, .minimum_samples = 2, .mode = mode});
    EXPECT_EQ(
        invalid_confidences.analyze(stock::AAPL, state).act, action::NO_ACTION);
    EXPECT_EQ(
        invalid_confidences.analyze(stock::AAPL, state).act, action::NO_ACTION);
    EXPECT_EQ(
        invalid_confidences.analyze(stock::AAPL, state).act, action::NO_ACTION);
    EXPECT_EQ(
        invalid_confidences.analyze(stock::AAPL, state).act, action::NO_ACTION);
  }
}

TEST(WindowAnalyzerTest, MajorityVoteModeRequiresStrictMajority) {
  trading_state state{};

  // Even window size 4: 2/4 is not strict majority; 3/4 is.
  window_analyzer window(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::BUY, .confidence = 0.6},
          {.act = action::BUY, .confidence = 0.8},
          {.act = action::NO_ACTION, .confidence = 0.0},
          {.act = action::NO_ACTION, .confidence = 0.0},
          // Bar 5 evicts BUY(0.6) -> [BUY(0.8), NO_ACTION, NO_ACTION, BUY(0.4)]
          {.act = action::BUY, .confidence = 0.4},
          // Bar 6 evicts BUY(0.8) -> [NO_ACTION, NO_ACTION, BUY(0.4),
          // BUY(1.0)] -> 2/4
          {.act = action::BUY, .confidence = 1.0},
          // Bar 7 evicts NO_ACTION -> [NO_ACTION, BUY(0.4), BUY(1.0),
          // BUY(0.7)] -> 3/4 -> BUY mean 0.7
          {.act = action::BUY, .confidence = 0.7},
      }),
      window_options{
          .size = 4,
          .minimum_samples = 4,
          .mode = window_mode::MAJORITY_VOTE,
      });

  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 4: 2 BUY, 2 NO_ACTION -> 2 * 2 > 4 is false -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 5: 2 BUY, 2 NO_ACTION -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 6: 2 BUY, 2 NO_ACTION -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 7: 3 BUY, 1 NO_ACTION -> 3 * 2 > 4 -> BUY with mean (0.4+1.0+0.7)/3.
  const decision bar7 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar7.act, action::BUY);
  EXPECT_NEAR(bar7.confidence, 0.7, 1e-12);

  // All NO_ACTION never wins majority vote.
  window_analyzer all_noop(
      std::make_unique<fake_analyzer>(NO_ACTION),
      window_options{.size = 3, .mode = window_mode::MAJORITY_VOTE});
  EXPECT_EQ(all_noop.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(all_noop.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(all_noop.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(WindowAnalyzerTest, AllAgreeModeRequiresUnanimousActiveAction) {
  trading_state state{};

  window_analyzer window(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::HOLD, .confidence = 0.5},
          {.act = action::SELL, .confidence = 0.6},
          {.act = action::SELL, .confidence = 0.8},
          {.act = action::SELL, .confidence = 1.0},
          {.act = action::NO_ACTION, .confidence = 0.0},
          {.act = action::NO_ACTION, .confidence = 0.0},
          {.act = action::NO_ACTION, .confidence = 0.0},
      }),
      window_options{
          .size = 3,
          .minimum_samples = 3,
          .mode = window_mode::ALL_AGREE,
      });

  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 3: [HOLD, SELL, SELL] -> disagree -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 4: [SELL(0.6), SELL(0.8), SELL(1.0)] -> unanimous SELL, mean 0.8.
  const decision bar4 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar4.act, action::SELL);
  EXPECT_NEAR(bar4.confidence, 0.8, 1e-12);
  // Bar 5: [SELL, SELL, NO_ACTION] -> disagree -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 7: [NO_ACTION, NO_ACTION, NO_ACTION] -> NO_ACTION never agrees.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(WindowAnalyzerTest, ConsecutiveModeChecksTrailingMinimumSamples) {
  trading_state state{};

  window_analyzer window(
      std::make_unique<fake_analyzer>(std::vector<decision>{
          {.act = action::SELL, .confidence = 0.9},
          {.act = action::BUY, .confidence = 0.4},
          // Bar 3: [SELL(0.9), BUY(0.4), BUY(0.8)] -> trailing 2 are BUY.
          {.act = action::BUY, .confidence = 0.8},
          // Bar 4: [SELL(0.9), BUY(0.4), BUY(0.8), BUY(0.6)] -> trailing 2
          // are BUY(0.8), BUY(0.6), mean = 0.7 (not including 0.4!).
          {.act = action::BUY, .confidence = 0.6},
          // Bar 5: trailing 2 are [BUY(0.6), NO_ACTION] -> NO_ACTION.
          NO_ACTION,
          // Bar 6: trailing 2 are [NO_ACTION, NO_ACTION] -> NO_ACTION.
          NO_ACTION,
      }),
      window_options{
          .size = 5,
          .minimum_samples = 2,
          .mode = window_mode::CONSECUTIVE,
      });

  // Bar 1: warmup (< 2).
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 2: [SELL, BUY] -> NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  // Bar 3: trailing 2 [BUY(0.4), BUY(0.8)] -> BUY(0.6).
  const decision bar3 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar3.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar3.confidence, 0.6);
  // Bar 4: trailing 2 [BUY(0.8), BUY(0.6)] -> BUY(0.7).
  const decision bar4 = window.analyze(stock::AAPL, state);
  EXPECT_EQ(bar4.act, action::BUY);
  EXPECT_DOUBLE_EQ(bar4.confidence, 0.7);
  // Bar 5 & 6: NO_ACTION.
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
}

TEST(WindowAnalyzerTest, IsolatesPerSymbolState) {
  trading_state state{};
  window_analyzer window(
      std::make_unique<fake_analyzer>(
          [](stock::Symbol symbol, const trading_state&) -> decision {
            if (symbol == stock::AAPL) {
              return {.act = action::BUY, .confidence = 0.9};
            }
            return {.act = action::SELL, .confidence = 0.4};
          }),
      window_options{
          .size = 2,
          .minimum_samples = 2,
          .mode = window_mode::ALL_AGREE,
      });

  EXPECT_EQ(window.analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(window.analyze(stock::NVDA, state).act, action::NO_ACTION);

  const decision aapl_second = window.analyze(stock::AAPL, state);
  EXPECT_EQ(aapl_second.act, action::BUY);
  EXPECT_DOUBLE_EQ(aapl_second.confidence, 0.9);

  const decision nvda_second = window.analyze(stock::NVDA, state);
  EXPECT_EQ(nvda_second.act, action::SELL);
  EXPECT_DOUBLE_EQ(nvda_second.confidence, 0.4);
}

TEST(WindowAnalyzerTest, LoadLogicalAnalyzerAndLoadAnalyzerProtoWiring) {
  trading_state state{};

  // Test CONSECUTIVE mode via load_logical_analyzer.
  Analyzer::Logical logical_proto;
  Analyzer::Logical::Window* window_proto = logical_proto.mutable_window();
  window_proto->mutable_child()->mutable_noop();
  window_proto->set_size(3);
  window_proto->set_minimum_samples(2);
  window_proto->set_mode(Analyzer::Logical::Window::CONSECUTIVE);

  std::unique_ptr<analyzer> loaded = load_logical_analyzer(
      logical_proto, [](const Analyzer&) -> std::unique_ptr<analyzer> {
        return std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::HOLD, .confidence = 0.2},
            {.act = action::BUY, .confidence = 0.5},
            {.act = action::BUY, .confidence = 0.9},
        });
      });
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->analyze(stock::AAPL, state).act, action::NO_ACTION);
  EXPECT_EQ(loaded->analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision result = loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.7);

  // Test MODE_UNSPECIFIED defaults to TOP_MEAN_CONFIDENCE and minimum_samples
  // 0 defaults to size.
  Analyzer::Logical default_proto;
  default_proto.mutable_window()->mutable_child()->mutable_noop();
  default_proto.mutable_window()->set_size(2);
  std::unique_ptr<analyzer> default_loaded = load_logical_analyzer(
      default_proto, [](const Analyzer&) -> std::unique_ptr<analyzer> {
        return std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::SELL, .confidence = 0.6},
            {.act = action::BUY, .confidence = 0.8},
        });
      });
  EXPECT_EQ(default_loaded->analyze(stock::AAPL, state).act, action::NO_ACTION);
  const decision default_second = default_loaded->analyze(stock::AAPL, state);
  EXPECT_EQ(default_second.act, action::BUY);
  EXPECT_DOUBLE_EQ(default_second.confidence, 0.8);

  // Missing child throws std::invalid_argument.
  Analyzer::Logical missing_child;
  missing_child.mutable_window()->set_size(2);
  EXPECT_THROW(
      (void)load_logical_analyzer(
          missing_child,
          [](const Analyzer&) { return std::make_unique<fake_analyzer>(); }),
      std::invalid_argument);

  // Unknown enum mode throws std::invalid_argument.
  Analyzer::Logical bad_mode;
  bad_mode.mutable_window()->mutable_child()->mutable_noop();
  bad_mode.mutable_window()->set_size(2);
  bad_mode.mutable_window()->set_mode(
      static_cast<Analyzer::Logical::Window::Mode>(99));
  EXPECT_THROW(
      (void)load_logical_analyzer(
          bad_mode,
          [](const Analyzer&) { return std::make_unique<fake_analyzer>(); }),
      std::invalid_argument);

  // Full load_analyzer(const Analyzer&) integration with LOGICAL Window.
  Analyzer root_proto;
  root_proto.mutable_logical()->CopyFrom(logical_proto);
  std::unique_ptr<analyzer> full_loaded = load_analyzer(root_proto);
  ASSERT_NE(full_loaded, nullptr);
  EXPECT_EQ(full_loaded->analyze(stock::AAPL, state).act, action::NO_ACTION);

  // Invalid window size rejected by load_analyzer validator.
  Analyzer invalid_size;
  invalid_size.mutable_logical()
      ->mutable_window()
      ->mutable_child()
      ->mutable_noop();
  invalid_size.mutable_logical()->mutable_window()->set_size(10001);
  EXPECT_THROW((void)load_analyzer(invalid_size), std::invalid_argument);
}

TEST(WindowAnalyzerTest, SupportsMaxWindowSize10000AndBoundaryModes) {
  trading_state state{};

  // Size 10000 with minimum_samples = 10000 across 10005 bars (check speed &
  // exact eviction at 10001).
  {
    int bar_index = 0;
    window_analyzer max_window(
        std::make_unique<fake_analyzer>(
            [&bar_index](stock::Symbol, const trading_state&) -> decision {
              ++bar_index;
              // Bar 1 is SELL(1.0); bars 2..10005 are BUY(0.5).
              if (bar_index == 1) {
                return {.act = action::SELL, .confidence = 1.0};
              }
              return {.act = action::BUY, .confidence = 0.5};
            }),
        window_options{
            .size = 10000,
            .minimum_samples = 10000,
            .mode = window_mode::ALL_AGREE});

    for (int i = 1; i < 10000; ++i) {
      EXPECT_EQ(max_window.analyze(stock::NVDA, state).act, action::NO_ACTION);
    }
    // Bar 10000: window has 1 SELL and 9999 BUY -> disagree -> NO_ACTION.
    EXPECT_EQ(max_window.analyze(stock::NVDA, state).act, action::NO_ACTION);
    // Bar 10001: SELL(1.0) is evicted! All 10000 bars are BUY(0.5) -> BUY.
    const decision bar10001 = max_window.analyze(stock::NVDA, state);
    EXPECT_EQ(bar10001.act, action::BUY);
    EXPECT_NEAR(bar10001.confidence, 0.5, 1e-12);
  }

  // Size 10000 with minimum_samples = 1 across all 4 modes.
  for (const window_mode mode : {
           window_mode::TOP_MEAN_CONFIDENCE,
           window_mode::MAJORITY_VOTE,
           window_mode::ALL_AGREE,
           window_mode::CONSECUTIVE,
       }) {
    window_analyzer minimum_one(
        std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::BUY, .confidence = 0.8},
            {.act = action::SELL, .confidence = 0.6},
        }),
        window_options{.size = 10000, .minimum_samples = 1, .mode = mode});
    const decision first = minimum_one.analyze(stock::AAPL, state);
    EXPECT_EQ(first.act, action::BUY);
    EXPECT_DOUBLE_EQ(first.confidence, 0.8);

    const decision second = minimum_one.analyze(stock::AAPL, state);
    if (mode == window_mode::CONSECUTIVE) {
      EXPECT_EQ(second.act, action::SELL);
      EXPECT_DOUBLE_EQ(second.confidence, 0.6);
    } else if (mode == window_mode::TOP_MEAN_CONFIDENCE) {
      EXPECT_EQ(second.act, action::BUY);
      EXPECT_DOUBLE_EQ(second.confidence, 0.8);
    } else {
      EXPECT_EQ(second.act, action::NO_ACTION);
    }
  }

  // Size = 1, minimum_samples = 1 with NO_ACTION vs HOLD vs BUY.
  {
    window_analyzer size_one(
        std::make_unique<fake_analyzer>(std::vector<decision>{
            NO_ACTION,
            {.act = action::HOLD, .confidence = 0.7},
            {.act = action::BUY, .confidence = 0.9},
        }),
        window_options{
            .size = 1, .minimum_samples = 1, .mode = window_mode::CONSECUTIVE});
    EXPECT_EQ(size_one.analyze(stock::AAPL, state).act, action::NO_ACTION);
    const decision hold_decision = size_one.analyze(stock::AAPL, state);
    EXPECT_EQ(hold_decision.act, action::HOLD);
    EXPECT_DOUBLE_EQ(hold_decision.confidence, 0.7);
    const decision buy_decision = size_one.analyze(stock::AAPL, state);
    EXPECT_EQ(buy_decision.act, action::BUY);
    EXPECT_DOUBLE_EQ(buy_decision.confidence, 0.9);
  }

  // ALL_AGREE with HOLD sequence.
  {
    window_analyzer hold_all_agree(
        std::make_unique<fake_analyzer>(
            decision{.act = action::HOLD, .confidence = 0.4}),
        window_options{
            .size = 3, .minimum_samples = 3, .mode = window_mode::ALL_AGREE});
    EXPECT_EQ(
        hold_all_agree.analyze(stock::AAPL, state).act, action::NO_ACTION);
    EXPECT_EQ(
        hold_all_agree.analyze(stock::AAPL, state).act, action::NO_ACTION);
    const decision third_decision = hold_all_agree.analyze(stock::AAPL, state);
    EXPECT_EQ(third_decision.act, action::HOLD);
    EXPECT_DOUBLE_EQ(third_decision.confidence, 0.4);
  }

  // MAJORITY_VOTE where HOLD wins strict majority.
  {
    window_analyzer hold_majority(
        std::make_unique<fake_analyzer>(std::vector<decision>{
            {.act = action::HOLD, .confidence = 0.4},
            {.act = action::BUY, .confidence = 0.9},
            {.act = action::HOLD, .confidence = 0.6},
        }),
        window_options{
            .size = 3,
            .minimum_samples = 3,
            .mode = window_mode::MAJORITY_VOTE});
    EXPECT_EQ(hold_majority.analyze(stock::AAPL, state).act, action::NO_ACTION);
    EXPECT_EQ(hold_majority.analyze(stock::AAPL, state).act, action::NO_ACTION);
    const decision third_decision = hold_majority.analyze(stock::AAPL, state);
    EXPECT_EQ(third_decision.act, action::HOLD);
    EXPECT_DOUBLE_EQ(third_decision.confidence, 0.5);
  }

  // Validate size 10000 via proto load_analyzer.
  Analyzer proto_max;
  proto_max.mutable_logical()
      ->mutable_window()
      ->mutable_child()
      ->mutable_noop();
  proto_max.mutable_logical()->mutable_window()->set_size(10000);
  proto_max.mutable_logical()->mutable_window()->set_minimum_samples(10000);
  EXPECT_NO_THROW((void)load_analyzer(proto_max));
}

} // namespace
} // namespace howling::logical
