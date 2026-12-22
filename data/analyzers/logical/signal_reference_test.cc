#include "data/analyzers/logical/signal_reference.h"

#include <memory>
#include <stdexcept>

#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/analyzers/logical/fake_analyzer.h"
#include "data/analyzers/logical/load_logical_analyzer.h"
#include "data/analyzers/logical/signal_cache.h"
#include "data/stock.pb.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

TEST(SignalReferenceTest, RejectsEmptySignalName) {
  EXPECT_THROW(signal_reference_analyzer(""), std::invalid_argument);
}

TEST(SignalReferenceTest, ResolvesBoundSignalAndIsolatesSymbols) {
  signal_reference_analyzer reference("trend");
  trading_state state;

  signal_cache::scoped_frame nvda_frame(stock::NVDA);
  nvda_frame.insert("trend", decision{.act = action::BUY, .confidence = 0.85});

  signal_cache::scoped_frame aapl_frame(stock::AAPL);
  aapl_frame.insert("trend", decision{.act = action::SELL, .confidence = 0.65});

  const decision nvda_decision = reference.analyze(stock::NVDA, state);
  EXPECT_EQ(nvda_decision.act, action::BUY);
  EXPECT_DOUBLE_EQ(nvda_decision.confidence, 0.85);

  const decision aapl_decision = reference.analyze(stock::AAPL, state);
  EXPECT_EQ(aapl_decision.act, action::SELL);
  EXPECT_DOUBLE_EQ(aapl_decision.confidence, 0.65);

  {
    signal_cache::scoped_frame inner_nvda_frame(stock::NVDA);
    inner_nvda_frame.insert(
        "trend", decision{.act = action::HOLD, .confidence = 0.25});

    const decision shadowed = reference.analyze(stock::NVDA, state);
    EXPECT_EQ(shadowed.act, action::HOLD);
    EXPECT_DOUBLE_EQ(shadowed.confidence, 0.25);
  }

  const decision restored = reference.analyze(stock::NVDA, state);
  EXPECT_EQ(restored.act, action::BUY);
  EXPECT_DOUBLE_EQ(restored.confidence, 0.85);
}

TEST(SignalReferenceTest, ThrowsWhenSignalUnbound) {
  signal_reference_analyzer reference("missing");
  trading_state state;

  EXPECT_THROW((void)reference.analyze(stock::NVDA, state), std::runtime_error);

  signal_cache::scoped_frame frame(stock::NVDA);
  frame.insert("other", decision{.act = action::BUY, .confidence = 0.9});
  EXPECT_THROW((void)reference.analyze(stock::NVDA, state), std::runtime_error);
  EXPECT_THROW((void)reference.analyze(stock::AAPL, state), std::runtime_error);
}

TEST(SignalReferenceTest, LoadsViaLoadLogicalAnalyzer) {
  auto noop_loader = [](const Analyzer&) {
    return std::make_unique<fake_analyzer>();
  };

  Analyzer::Logical valid_proto;
  valid_proto.mutable_signal_reference()->set_name("alpha");
  std::unique_ptr<analyzer> loaded =
      load_logical_analyzer(valid_proto, noop_loader);
  ASSERT_NE(loaded, nullptr);

  trading_state state;
  signal_cache::scoped_frame frame(stock::NVDA);
  frame.insert("alpha", decision{.act = action::BUY, .confidence = 0.72});
  const decision result = loaded->analyze(stock::NVDA, state);
  EXPECT_EQ(result.act, action::BUY);
  EXPECT_DOUBLE_EQ(result.confidence, 0.72);

  Analyzer::Logical empty_name_proto;
  empty_name_proto.mutable_signal_reference()->set_name("");
  EXPECT_THROW(
      (void)load_logical_analyzer(empty_name_proto, noop_loader),
      std::invalid_argument);
}

} // namespace
} // namespace howling::logical
