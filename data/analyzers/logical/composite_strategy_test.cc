#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>

#include "data/aggregate.h"
#include "data/analyzer.h"
#include "data/analyzer.pb.h"
#include "data/candle.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "data/utilities.h"
#include "environment/runfiles.h"
#include "time/conversion.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

constexpr double INITIAL_FUNDS = 100'000.0;
constexpr int TRADE_QUANTITY = 10;

Analyzer make_signal_reference(std::string_view name) {
  Analyzer proto;
  proto.mutable_logical()->mutable_signal_reference()->set_name(
      std::string(name));
  return proto;
}

stock::History load_nvda_history() {
  return read_history(
      runfile(get_history_file_path(stock::NVDA, "2026-01-30").string()));
}

Analyzer build_multi_indicator_composite_strategy() {
  Analyzer root;
  Analyzer::Logical::Scope* scope = root.mutable_logical()->mutable_scope();
  auto* signals = scope->mutable_signals();

  // Market-hours governor: opens at 9:30 AM ET, tapers buys from 2:00 PM ET,
  // blocks new buys at 3:00 PM ET, and liquidates positions at 3:30 PM ET.
  Analyzer::MarketHours* market_hours =
      (*signals)["market_hours"].mutable_market_hours();
  market_hours->set_open_hour(9.5f);
  market_hours->set_close_hour(15.5f);
  market_hours->set_taper_start_hour(14.0f);
  market_hours->set_buy_cutoff_hour(15.0f);

  // Leaf technical indicators across 1-minute and 5-minute timeframes.
  Analyzer::Macd* macd1 = (*signals)["macd1"].mutable_macd();
  macd1->set_period(Analyzer::ONE);
  macd1->set_crossover_scaler(5.0);

  Analyzer::Macd* macd5 = (*signals)["macd5"].mutable_macd();
  macd5->set_period(Analyzer::FIVE);
  macd5->set_crossover_scaler(5.0);

  (*signals)["bollinger"].mutable_bollinger()->set_confidence_scaler(1.0);

  Analyzer::Rsi* rsi = (*signals)["rsi"].mutable_rsi();
  rsi->set_candle_period(Analyzer::ONE);
  rsi->set_period(14);
  rsi->set_oversold_threshold(30.0);
  rsi->set_overbought_threshold(70.0);

  Analyzer::Atr* atr = (*signals)["atr"].mutable_atr();
  atr->set_candle_period(Analyzer::ONE);
  atr->set_period(14);
  atr->set_baseline_period(30);
  atr->set_high_volatility_ratio(2.0);

  Analyzer::Vwap* vwap = (*signals)["vwap"].mutable_vwap();
  vwap->set_mode(Analyzer::Vwap::TREND_FILTER);
  vwap->set_deviation_threshold(0.001);
  vwap->set_min_candles(5);

  Analyzer::Cmf* cmf = (*signals)["cmf"].mutable_cmf();
  cmf->set_period(Analyzer::ONE);
  cmf->set_lookback_periods(14);
  cmf->set_threshold(0.05);
  cmf->set_confidence_scaler(2.0);

  Analyzer::EmaRibbon* ema_ribbon =
      (*signals)["ema_ribbon"].mutable_ema_ribbon();
  ema_ribbon->set_candle_period(Analyzer::ONE);
  ema_ribbon->add_periods(5);
  ema_ribbon->add_periods(13);
  ema_ribbon->add_periods(21);
  ema_ribbon->set_min_spread_ratio(0.0005);
  ema_ribbon->set_confidence_scaler(100.0);

  Analyzer::Profit* profit = (*signals)["profit"].mutable_profit();
  profit->set_minimum_profit(0.1);
  profit->set_confidence_scaler(1.0);

  // Rolling 5-bar window over 5-minute MACD.
  Analyzer::Logical::Window* macd5_window =
      (*signals)["macd5_window"].mutable_logical()->mutable_window();
  *macd5_window->mutable_child() = make_signal_reference("macd5");
  macd5_window->set_size(5);
  macd5_window->set_minimum_samples(3);
  macd5_window->set_mode(Analyzer::Logical::Window::TOP_MEAN_CONFIDENCE);

  // Weighted trend vote blending MACD1, VWAP, CMF, and EMA Ribbon.
  Analyzer::Logical::WeightedVote* trend_vote =
      (*signals)["trend_vote"].mutable_logical()->mutable_weighted_vote();
  trend_vote->set_buy_threshold(0.25);
  trend_vote->set_sell_threshold(0.25);
  trend_vote->set_hold_dampens(true);

  Analyzer::Logical::WeightedVote::Entry* macd1_entry =
      trend_vote->add_entries();
  *macd1_entry->mutable_analyzer() = make_signal_reference("macd1");
  macd1_entry->set_weight(1.5);

  Analyzer::Logical::WeightedVote::Entry* vwap_entry =
      trend_vote->add_entries();
  *vwap_entry->mutable_analyzer() = make_signal_reference("vwap");
  vwap_entry->set_weight(1.0);

  Analyzer::Logical::WeightedVote::Entry* cmf_entry = trend_vote->add_entries();
  *cmf_entry->mutable_analyzer() = make_signal_reference("cmf");
  cmf_entry->set_weight(1.0);

  Analyzer::Logical::WeightedVote::Entry* ribbon_entry =
      trend_vote->add_entries();
  *ribbon_entry->mutable_analyzer() = make_signal_reference("ema_ribbon");
  ribbon_entry->set_weight(1.5);

  // Mean-reversion consensus across Bollinger Bands and RSI.
  Analyzer::Logical::Consensus* reversion_consensus =
      (*signals)["reversion_consensus"].mutable_logical()->mutable_consensus();
  *reversion_consensus->add_children() = make_signal_reference("bollinger");
  *reversion_consensus->add_children() = make_signal_reference("rsi");
  reversion_consensus->set_minimum_agreement(1);
  reversion_consensus->set_confidence_aggregation(Analyzer::Logical::MEAN);
  reversion_consensus->set_obey_hold(false);

  // Body: MarketHours gate wrapping Priority(exit branch, entry branch).
  Analyzer::Logical::Gate* hours_gate =
      scope->mutable_body()->mutable_logical()->mutable_gate();
  *hours_gate->mutable_gate() = make_signal_reference("market_hours");
  hours_gate->add_gated_actions(trading::BUY);
  hours_gate->set_taper_mode(Analyzer::Logical::Gate::MULTIPLICATIVE);
  hours_gate->set_passthrough_gate_sell(true);

  Analyzer::Logical::Priority* outer_priority =
      hours_gate->mutable_target()->mutable_logical()->mutable_priority();

  // Branch 1: Position exit when CAN_SELL and either profit target or
  // non-bullish reversion sell triggers.
  Analyzer::Logical::Conditional* exit_conditional =
      outer_priority->add_children()->mutable_logical()->mutable_conditional();
  Analyzer::Logical::Condition::Group* exit_all_of =
      exit_conditional->mutable_condition()->mutable_all_of();
  exit_all_of->add_conditions()->set_state(
      Analyzer::Logical::Condition::CAN_SELL);

  Analyzer::Logical::Condition::Group* exit_any_of =
      exit_all_of->add_conditions()->mutable_any_of();
  Analyzer::Logical::Condition::DecisionMatch* profit_match =
      exit_any_of->add_conditions()->mutable_decision();
  *profit_match->mutable_source() = make_signal_reference("profit");
  profit_match->add_actions(trading::SELL);
  profit_match->set_minimum_confidence(0.2);

  Analyzer::Logical::Condition::Group* reversion_exit =
      exit_any_of->add_conditions()->mutable_all_of();
  Analyzer::Logical::Condition::DecisionMatch* consensus_sell =
      reversion_exit->add_conditions()->mutable_decision();
  *consensus_sell->mutable_source() =
      make_signal_reference("reversion_consensus");
  consensus_sell->add_actions(trading::SELL);

  Analyzer::Logical::Condition::DecisionMatch* macd5_not_buy =
      reversion_exit->add_conditions()->mutable_not_()->mutable_decision();
  *macd5_not_buy->mutable_source() = make_signal_reference("macd5_window");
  macd5_not_buy->add_actions(trading::BUY);

  Analyzer::Logical::Filter* exit_filter =
      exit_conditional->mutable_then_analyzer()
          ->mutable_logical()
          ->mutable_filter();
  exit_filter->add_allow_actions(trading::SELL);
  exit_filter->set_confidence_scale(1.0);
  Analyzer::Logical::Priority* exit_priority =
      exit_filter->mutable_child()->mutable_logical()->mutable_priority();
  Analyzer::Logical::Filter* profit_sell_filter =
      exit_priority->add_children()->mutable_logical()->mutable_filter();
  *profit_sell_filter->mutable_child() = make_signal_reference("profit");
  profit_sell_filter->add_allow_actions(trading::SELL);
  *exit_priority->add_children() = make_signal_reference("reversion_consensus");

  // Branch 2: ATR-gated entry when MARKET_OPEN, CAN_BUY, and 5m MACD is not
  // bearish.
  Analyzer::Logical::Gate* atr_gate =
      outer_priority->add_children()->mutable_logical()->mutable_gate();
  *atr_gate->mutable_gate() = make_signal_reference("atr");
  atr_gate->add_gated_actions(trading::BUY);
  atr_gate->set_taper_mode(Analyzer::Logical::Gate::LINEAR_THRESHOLD);

  Analyzer::Logical::Conditional* entry_conditional =
      atr_gate->mutable_target()->mutable_logical()->mutable_conditional();
  Analyzer::Logical::Condition::Group* entry_all_of =
      entry_conditional->mutable_condition()->mutable_all_of();
  entry_all_of->add_conditions()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  entry_all_of->add_conditions()->set_state(
      Analyzer::Logical::Condition::CAN_BUY);

  Analyzer::Logical::Condition::DecisionMatch* macd5_not_sell =
      entry_all_of->add_conditions()->mutable_not_()->mutable_decision();
  *macd5_not_sell->mutable_source() = make_signal_reference("macd5_window");
  macd5_not_sell->add_actions(trading::SELL);

  Analyzer::Logical::Filter* entry_filter =
      entry_conditional->mutable_then_analyzer()
          ->mutable_logical()
          ->mutable_filter();
  entry_filter->add_allow_actions(trading::BUY);
  entry_filter->set_minimum_confidence(0.1);
  entry_filter->set_minimum_exclusive(true);

  Analyzer::Logical::Priority* entry_priority =
      entry_filter->mutable_child()->mutable_logical()->mutable_priority();
  *entry_priority->add_children() = make_signal_reference("trend_vote");
  *entry_priority->add_children() =
      make_signal_reference("reversion_consensus");

  entry_conditional->mutable_else_analyzer()->mutable_noop();
  return root;
}

struct replay_summary {
  int total_bars = 0;
  int buy_signals = 0;
  int sell_signals = 0;
  int hold_signals = 0;
  int late_day_buys = 0;
  bool observed_end_of_day_liquidation = false;
};

replay_summary replay_nvda_day(
    analyzer& strategy,
    const stock::History& history,
    bool seed_initial_position = false) {
  trading_state state{
      .available_stocks = {stock::NVDA},
      .account_id = "composite-strategy-test",
      .initial_funds = INITIAL_FUNDS,
      .available_funds = INITIAL_FUNDS,
  };
  if (seed_initial_position && !history.candles().empty()) {
    state.positions[stock::NVDA].push_back(
        {.symbol = stock::NVDA,
         .price = history.candles(0).close(),
         .quantity = TRADE_QUANTITY});
  }

  replay_summary summary;
  for (const Candle& candle : history.candles()) {
    state.time_now =
        to_std_chrono(candle.opened_at()) + to_std_chrono(candle.duration());
    add_next_minute(state.market[stock::NVDA], candle);

    const decision result = strategy.analyze(stock::NVDA, state);
    EXPECT_TRUE(std::isfinite(result.confidence));
    EXPECT_GE(result.confidence, 0.0);
    EXPECT_LE(result.confidence, 1.0);
    ++summary.total_bars;

    const double market_hour = static_cast<double>(state.market_hour()) +
        (static_cast<double>(state.market_minute()) / 60.0);

    if (result.act == action::BUY) {
      ++summary.buy_signals;
      if (market_hour >= 15.0) ++summary.late_day_buys;
      const double order_cost = candle.close() * TRADE_QUANTITY;
      if (state.available_funds >= order_cost) {
        state.available_funds -= order_cost;
        state.positions[stock::NVDA].push_back(
            {.symbol = stock::NVDA,
             .price = candle.close(),
             .quantity = TRADE_QUANTITY});
      }
    } else if (result.act == action::SELL) {
      ++summary.sell_signals;
      if (market_hour >= 15.5 && !state.positions[stock::NVDA].empty()) {
        summary.observed_end_of_day_liquidation = true;
      }
      for (const trading_state::position& position :
           state.positions[stock::NVDA]) {
        state.available_funds += candle.close() * position.quantity;
      }
      state.positions[stock::NVDA].clear();
    } else if (result.act == action::HOLD) {
      ++summary.hold_signals;
    }
  }
  return summary;
}

TEST(
    CompositeStrategyTest,
    ReplaysNvdaHistoryWithAllLogicalCombinatorsAndLeaves) {
  const stock::History history = load_nvda_history();
  ASSERT_GT(history.candles_size(), 100);

  const Analyzer strategy_proto = build_multi_indicator_composite_strategy();
  std::unique_ptr<analyzer> strategy = load_analyzer(strategy_proto);
  ASSERT_NE(strategy, nullptr);

  const replay_summary summary = replay_nvda_day(*strategy, history);
  EXPECT_EQ(summary.total_bars, history.candles_size());
  EXPECT_GT(summary.buy_signals + summary.sell_signals, 0);
  EXPECT_EQ(summary.late_day_buys, 0);
}

TEST(
    CompositeStrategyTest,
    NestedScopesShadowAndEnforceMarketHoursBuyCutoffAndLiquidation) {
  const stock::History history = load_nvda_history();
  ASSERT_GT(history.candles_size(), 100);

  Analyzer root;
  Analyzer::Logical::Scope* outer = root.mutable_logical()->mutable_scope();
  Analyzer::MarketHours* outer_hours =
      (*outer->mutable_signals())["hours"].mutable_market_hours();
  outer_hours->set_open_hour(9.5f);
  outer_hours->set_close_hour(15.5f);
  outer_hours->set_taper_start_hour(14.0f);
  outer_hours->set_buy_cutoff_hour(15.0f);

  Analyzer::Rsi* rsi = (*outer->mutable_signals())["signal"].mutable_rsi();
  rsi->set_candle_period(Analyzer::ONE);
  rsi->set_period(14);

  // Inner scope shadows "signal" with a Window(CONSECUTIVE) over Bollinger
  // while still reading outer "hours".
  Analyzer::Logical::Scope* inner =
      outer->mutable_body()->mutable_logical()->mutable_scope();
  Analyzer::Logical::Window* window =
      (*inner->mutable_signals())["signal"].mutable_logical()->mutable_window();
  window->mutable_child()->mutable_bollinger()->set_confidence_scaler(1.5);
  window->set_size(3);
  window->set_minimum_samples(2);
  window->set_mode(Analyzer::Logical::Window::CONSECUTIVE);

  Analyzer::Logical::Gate* gate =
      inner->mutable_body()->mutable_logical()->mutable_gate();
  *gate->mutable_gate() = make_signal_reference("hours");
  gate->add_gated_actions(trading::BUY);
  gate->set_taper_mode(Analyzer::Logical::Gate::NO_TAPER);
  gate->set_block_threshold(0.99);
  gate->set_passthrough_gate_sell(true);
  *gate->mutable_target() = make_signal_reference("signal");

  std::unique_ptr<analyzer> strategy = load_analyzer(root);
  ASSERT_NE(strategy, nullptr);

  const replay_summary summary =
      replay_nvda_day(*strategy, history, /*seed_initial_position=*/true);
  EXPECT_EQ(summary.total_bars, history.candles_size());
  EXPECT_EQ(summary.late_day_buys, 0);
  EXPECT_TRUE(summary.observed_end_of_day_liquidation);
}

TEST(CompositeStrategyTest, IsolatesPerSymbolStateDuringInterleavedReplay) {
  const stock::History history = load_nvda_history();
  ASSERT_GT(history.candles_size(), 60);

  std::unique_ptr<analyzer> strategy =
      load_analyzer(build_multi_indicator_composite_strategy());
  ASSERT_NE(strategy, nullptr);

  trading_state state{
      .available_stocks = {stock::NVDA, stock::AAPL},
      .account_id = "multi-symbol-composite-test",
      .initial_funds = INITIAL_FUNDS,
      .available_funds = INITIAL_FUNDS,
  };

  for (int i = 0; i < 60; ++i) {
    const Candle& nvda_candle = history.candles(i);
    Candle aapl_candle = nvda_candle;
    aapl_candle.set_open(nvda_candle.open() * 0.5);
    aapl_candle.set_close(nvda_candle.close() * 0.5);
    aapl_candle.set_high(nvda_candle.high() * 0.5);
    aapl_candle.set_low(nvda_candle.low() * 0.5);

    state.time_now = to_std_chrono(nvda_candle.opened_at()) +
        to_std_chrono(nvda_candle.duration());
    add_next_minute(state.market[stock::NVDA], nvda_candle);
    add_next_minute(state.market[stock::AAPL], aapl_candle);

    const decision nvda_decision = strategy->analyze(stock::NVDA, state);
    const decision aapl_decision = strategy->analyze(stock::AAPL, state);
    EXPECT_TRUE(std::isfinite(nvda_decision.confidence));
    EXPECT_TRUE(std::isfinite(aapl_decision.confidence));
    EXPECT_GE(nvda_decision.confidence, 0.0);
    EXPECT_LE(nvda_decision.confidence, 1.0);
    EXPECT_GE(aapl_decision.confidence, 0.0);
    EXPECT_LE(aapl_decision.confidence, 1.0);
  }
}

} // namespace
} // namespace howling::logical
