#include "data/analyzer_validator.h"

#include <limits>
#include <memory>
#include <stdexcept>

#include "data/analyzer.pb.h"
#include "data/load_analyzer.h"
#include "data/stock.pb.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

constexpr double QUIET_NAN = std::numeric_limits<double>::quiet_NaN();
constexpr double POS_INF = std::numeric_limits<double>::infinity();
constexpr double NEG_INF = -std::numeric_limits<double>::infinity();
constexpr float FLOAT_NAN = std::numeric_limits<float>::quiet_NaN();
constexpr float FLOAT_INF = std::numeric_limits<float>::infinity();

TEST(AnalyzerValidatorTest, ExposesExpectedLimitConstants) {
  EXPECT_EQ(MAX_ANALYZER_DEPTH, 64);
  EXPECT_EQ(MAX_ANALYZER_NODES, 256);
  EXPECT_EQ(MAX_WINDOW_SIZE, 10'000);
}

TEST(AnalyzerValidatorTest, RejectsUnsetType) {
  Analyzer proto;
  EXPECT_THROW(validate_analyzer(proto), std::invalid_argument);
  EXPECT_THROW((void)load_analyzer(proto), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, AcceptsRecognizedLeafTypes) {
  Analyzer noop;
  noop.mutable_noop();
  EXPECT_NO_THROW(validate_analyzer(noop));

  Analyzer howling_proto;
  howling_proto.mutable_howling();
  EXPECT_NO_THROW(validate_analyzer(howling_proto));

  Analyzer atr;
  atr.mutable_atr()->set_candle_period(Analyzer::ONE);
  EXPECT_NO_THROW(validate_analyzer(atr));
}

TEST(AnalyzerValidatorTest, RejectsZigZagProtoWhilePreservingStringLoader) {
  Analyzer zig_zag;
  zig_zag.mutable_zig_zag()->set_threshold(0.05);
  EXPECT_THROW(validate_analyzer(zig_zag), std::invalid_argument);
  EXPECT_THROW((void)load_analyzer(zig_zag), std::invalid_argument);

  stock::History history;
  history.set_symbol(stock::NVDA);
  for (int i = 0; i < 3; ++i) {
    Candle* candle = history.add_candles();
    candle->set_open(100.0 + i);
    candle->set_high(101.0 + i);
    candle->set_low(99.0 + i);
    candle->set_close(100.5 + i);
  }
  std::unique_ptr<analyzer> cli_zig_zag = load_analyzer("zig_zag", history);
  EXPECT_NE(cli_zig_zag, nullptr);
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesAtrOptions) {
  Analyzer valid;
  valid.mutable_atr()->set_candle_period(Analyzer::ONE);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_atr()->set_candle_period(Analyzer::FIVE);
  valid.mutable_atr()->set_period(10);
  valid.mutable_atr()->set_baseline_period(30);
  valid.mutable_atr()->set_high_volatility_ratio(2.0);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer missing_period;
  missing_period.mutable_atr();
  EXPECT_THROW((void)load_analyzer(missing_period), std::invalid_argument);

  Analyzer unknown_period;
  unknown_period.mutable_atr()->set_candle_period(
      static_cast<Analyzer::Period>(99));
  EXPECT_THROW((void)load_analyzer(unknown_period), std::invalid_argument);

  Analyzer bad_period = valid;
  bad_period.mutable_atr()->set_period(-1);
  EXPECT_THROW((void)load_analyzer(bad_period), std::invalid_argument);

  Analyzer bad_baseline = valid;
  bad_baseline.mutable_atr()->set_baseline_period(-5);
  EXPECT_THROW((void)load_analyzer(bad_baseline), std::invalid_argument);

  for (const double bad_ratio : {-0.1, QUIET_NAN, POS_INF, NEG_INF}) {
    Analyzer bad_atr = valid;
    bad_atr.mutable_atr()->set_high_volatility_ratio(bad_ratio);
    EXPECT_THROW((void)load_analyzer(bad_atr), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesBollingerOptions) {
  Analyzer valid;
  valid.mutable_bollinger();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_bollinger()->set_confidence_scaler(2.5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  for (const double bad_scaler : {-1.0, QUIET_NAN, POS_INF, NEG_INF}) {
    Analyzer bad;
    bad.mutable_bollinger()->set_confidence_scaler(bad_scaler);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesCmfOptions) {
  Analyzer valid;
  valid.mutable_cmf()->set_period(Analyzer::TWENTY);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_cmf()->set_lookback_periods(14);
  valid.mutable_cmf()->set_threshold(0.25);
  valid.mutable_cmf()->set_confidence_scaler(1.5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer missing_period;
  missing_period.mutable_cmf();
  EXPECT_THROW((void)load_analyzer(missing_period), std::invalid_argument);

  Analyzer bad_lookback = valid;
  bad_lookback.mutable_cmf()->set_lookback_periods(-1);
  EXPECT_THROW((void)load_analyzer(bad_lookback), std::invalid_argument);

  for (const double bad_threshold : {-0.01, 1.0, 1.5, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_cmf()->set_threshold(bad_threshold);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }

  for (const double bad_scaler : {-0.5, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_cmf()->set_confidence_scaler(bad_scaler);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesEmaRibbonOptions) {
  Analyzer valid;
  valid.mutable_ema_ribbon()->set_candle_period(Analyzer::ONE);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_ema_ribbon()->add_periods(5);
  valid.mutable_ema_ribbon()->add_periods(13);
  valid.mutable_ema_ribbon()->set_min_spread_ratio(0.002);
  valid.mutable_ema_ribbon()->set_confidence_scaler(50.0);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer missing_period;
  missing_period.mutable_ema_ribbon();
  EXPECT_THROW((void)load_analyzer(missing_period), std::invalid_argument);

  Analyzer single_period;
  single_period.mutable_ema_ribbon()->set_candle_period(Analyzer::ONE);
  single_period.mutable_ema_ribbon()->add_periods(9);
  EXPECT_THROW((void)load_analyzer(single_period), std::invalid_argument);

  Analyzer non_positive_period;
  non_positive_period.mutable_ema_ribbon()->set_candle_period(Analyzer::ONE);
  non_positive_period.mutable_ema_ribbon()->add_periods(9);
  non_positive_period.mutable_ema_ribbon()->add_periods(0);
  EXPECT_THROW((void)load_analyzer(non_positive_period), std::invalid_argument);

  Analyzer duplicate_period;
  duplicate_period.mutable_ema_ribbon()->set_candle_period(Analyzer::ONE);
  duplicate_period.mutable_ema_ribbon()->add_periods(9);
  duplicate_period.mutable_ema_ribbon()->add_periods(21);
  duplicate_period.mutable_ema_ribbon()->add_periods(9);
  EXPECT_THROW((void)load_analyzer(duplicate_period), std::invalid_argument);

  for (const double bad_spread : {-0.001, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_ema_ribbon()->set_min_spread_ratio(bad_spread);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }

  for (const double bad_scaler : {-1.0, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_ema_ribbon()->set_confidence_scaler(bad_scaler);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesGapMomentumOptions) {
  Analyzer valid;
  valid.mutable_gap_momentum();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_gap_momentum()->set_momentum_gap_threshold(0.02);
  valid.mutable_gap_momentum()->set_fill_gap_threshold(0.03);
  valid.mutable_gap_momentum()->set_high_relative_volume(1.5);
  valid.mutable_gap_momentum()->set_low_relative_volume(0.8);
  valid.mutable_gap_momentum()->set_opening_window_minutes(10);
  valid.mutable_gap_momentum()->set_active_window_minutes(10);
  valid.mutable_gap_momentum()->set_volume_baseline_days(5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  for (const double bad_value : {-0.1, QUIET_NAN, POS_INF}) {
    Analyzer bad_momentum = valid;
    bad_momentum.mutable_gap_momentum()->set_momentum_gap_threshold(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_momentum), std::invalid_argument);

    Analyzer bad_fill = valid;
    bad_fill.mutable_gap_momentum()->set_fill_gap_threshold(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_fill), std::invalid_argument);

    Analyzer bad_high_vol = valid;
    bad_high_vol.mutable_gap_momentum()->set_high_relative_volume(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_high_vol), std::invalid_argument);

    Analyzer bad_low_vol = valid;
    bad_low_vol.mutable_gap_momentum()->set_low_relative_volume(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_low_vol), std::invalid_argument);
  }

  Analyzer bad_opening;
  bad_opening.mutable_gap_momentum()->set_opening_window_minutes(-1);
  EXPECT_THROW((void)load_analyzer(bad_opening), std::invalid_argument);

  Analyzer bad_active;
  bad_active.mutable_gap_momentum()->set_active_window_minutes(-1);
  EXPECT_THROW((void)load_analyzer(bad_active), std::invalid_argument);

  Analyzer bad_baseline;
  bad_baseline.mutable_gap_momentum()->set_volume_baseline_days(-1);
  EXPECT_THROW((void)load_analyzer(bad_baseline), std::invalid_argument);

  Analyzer inverted_windows;
  inverted_windows.mutable_gap_momentum()->set_opening_window_minutes(20);
  inverted_windows.mutable_gap_momentum()->set_active_window_minutes(10);
  EXPECT_THROW((void)load_analyzer(inverted_windows), std::invalid_argument);

  Analyzer exceeds_default_active;
  exceeds_default_active.mutable_gap_momentum()->set_opening_window_minutes(91);
  EXPECT_THROW(
      (void)load_analyzer(exceeds_default_active), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesMacdOptions) {
  Analyzer valid;
  valid.mutable_macd()->set_period(Analyzer::FIVE);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_macd()->set_crossover_scaler(2.5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer missing_period;
  missing_period.mutable_macd();
  EXPECT_THROW((void)load_analyzer(missing_period), std::invalid_argument);

  for (const double bad_scaler : {-2.0, QUIET_NAN, POS_INF, NEG_INF}) {
    Analyzer bad = valid;
    bad.mutable_macd()->set_crossover_scaler(bad_scaler);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesMarketHoursOptions) {
  Analyzer valid;
  valid.mutable_market_hours();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_market_hours()->set_open_hour(9.5f);
  valid.mutable_market_hours()->set_close_hour(24.0f);
  valid.mutable_market_hours()->set_taper_start_hour(0.0f);
  valid.mutable_market_hours()->set_buy_cutoff_hour(0.0f);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer inverted_hours;
  inverted_hours.mutable_market_hours()->set_open_hour(16.0f);
  inverted_hours.mutable_market_hours()->set_close_hour(15.0f);
  EXPECT_THROW((void)load_analyzer(inverted_hours), std::invalid_argument);

  Analyzer equal_hours;
  equal_hours.mutable_market_hours()->set_open_hour(12.0f);
  equal_hours.mutable_market_hours()->set_close_hour(12.0f);
  EXPECT_THROW((void)load_analyzer(equal_hours), std::invalid_argument);

  Analyzer out_of_range_open;
  out_of_range_open.mutable_market_hours()->set_open_hour(24.0f);
  EXPECT_THROW((void)load_analyzer(out_of_range_open), std::invalid_argument);

  Analyzer negative_open;
  negative_open.mutable_market_hours()->set_open_hour(-1.0f);
  EXPECT_THROW((void)load_analyzer(negative_open), std::invalid_argument);

  Analyzer out_of_range_close;
  out_of_range_close.mutable_market_hours()->set_close_hour(24.5f);
  EXPECT_THROW((void)load_analyzer(out_of_range_close), std::invalid_argument);

  Analyzer inverted_taper;
  inverted_taper.mutable_market_hours()->set_taper_start_hour(15.5f);
  inverted_taper.mutable_market_hours()->set_buy_cutoff_hour(15.0f);
  EXPECT_THROW((void)load_analyzer(inverted_taper), std::invalid_argument);

  Analyzer negative_taper;
  negative_taper.mutable_market_hours()->set_taper_start_hour(-0.5f);
  EXPECT_THROW((void)load_analyzer(negative_taper), std::invalid_argument);

  Analyzer cutoff_past_day;
  cutoff_past_day.mutable_market_hours()->set_buy_cutoff_hour(24.5f);
  EXPECT_THROW((void)load_analyzer(cutoff_past_day), std::invalid_argument);

  for (const float bad_float : {FLOAT_NAN, FLOAT_INF}) {
    Analyzer bad_open;
    bad_open.mutable_market_hours()->set_open_hour(bad_float);
    EXPECT_THROW((void)load_analyzer(bad_open), std::invalid_argument);

    Analyzer bad_close;
    bad_close.mutable_market_hours()->set_close_hour(bad_float);
    EXPECT_THROW((void)load_analyzer(bad_close), std::invalid_argument);

    Analyzer bad_taper;
    bad_taper.mutable_market_hours()->set_taper_start_hour(bad_float);
    EXPECT_THROW((void)load_analyzer(bad_taper), std::invalid_argument);

    Analyzer bad_cutoff;
    bad_cutoff.mutable_market_hours()->set_buy_cutoff_hour(bad_float);
    EXPECT_THROW((void)load_analyzer(bad_cutoff), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesPivotPointsOptions) {
  Analyzer valid;
  valid.mutable_pivot_points();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_pivot_points()->set_proximity_threshold(0.01);
  valid.mutable_pivot_points()->set_confidence_scaler(1.5);
  valid.mutable_pivot_points()->set_major_confidence(1.0);
  valid.mutable_pivot_points()->set_minor_confidence(0.5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  for (const double bad_proximity : {-0.1, 1.0, 1.5, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_pivot_points()->set_proximity_threshold(bad_proximity);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }

  for (const double bad_scaler : {-0.1, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_pivot_points()->set_confidence_scaler(bad_scaler);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }

  for (const double bad_conf : {-0.1, 1.1, QUIET_NAN, POS_INF}) {
    Analyzer bad_major = valid;
    bad_major.mutable_pivot_points()->set_major_confidence(bad_conf);
    EXPECT_THROW((void)load_analyzer(bad_major), std::invalid_argument);

    Analyzer bad_minor = valid;
    bad_minor.mutable_pivot_points()->set_minor_confidence(bad_conf);
    EXPECT_THROW((void)load_analyzer(bad_minor), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesProfitOptions) {
  Analyzer valid;
  valid.mutable_profit();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_profit()->set_minimum_profit(0.25);
  valid.mutable_profit()->set_confidence_scaler(0.5);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  for (const double bad_value : {0.0, -0.1, QUIET_NAN, POS_INF, NEG_INF}) {
    Analyzer bad_min;
    bad_min.mutable_profit()->set_minimum_profit(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_min), std::invalid_argument);

    Analyzer bad_scaler;
    bad_scaler.mutable_profit()->set_confidence_scaler(bad_value);
    EXPECT_THROW((void)load_analyzer(bad_scaler), std::invalid_argument);
  }
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesRsiOptions) {
  Analyzer valid;
  valid.mutable_rsi()->set_candle_period(Analyzer::ONE);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_rsi()->set_period(10);
  valid.mutable_rsi()->set_oversold_threshold(25.0);
  valid.mutable_rsi()->set_overbought_threshold(75.0);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer missing_period;
  missing_period.mutable_rsi();
  EXPECT_THROW((void)load_analyzer(missing_period), std::invalid_argument);

  Analyzer bad_period = valid;
  bad_period.mutable_rsi()->set_period(-1);
  EXPECT_THROW((void)load_analyzer(bad_period), std::invalid_argument);

  Analyzer negative_oversold = valid;
  negative_oversold.mutable_rsi()->set_oversold_threshold(-5.0);
  EXPECT_THROW((void)load_analyzer(negative_oversold), std::invalid_argument);

  Analyzer inverted_thresholds;
  inverted_thresholds.mutable_rsi()->set_candle_period(Analyzer::ONE);
  inverted_thresholds.mutable_rsi()->set_oversold_threshold(70.0);
  EXPECT_THROW((void)load_analyzer(inverted_thresholds), std::invalid_argument);

  Analyzer too_high_overbought = valid;
  too_high_overbought.mutable_rsi()->set_overbought_threshold(100.0);
  EXPECT_THROW((void)load_analyzer(too_high_overbought), std::invalid_argument);

  Analyzer nan_oversold = valid;
  nan_oversold.mutable_rsi()->set_oversold_threshold(QUIET_NAN);
  EXPECT_THROW((void)load_analyzer(nan_oversold), std::invalid_argument);

  Analyzer inf_overbought = valid;
  inf_overbought.mutable_rsi()->set_overbought_threshold(POS_INF);
  EXPECT_THROW((void)load_analyzer(inf_overbought), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, LoadAnalyzerValidatesVwapOptions) {
  Analyzer valid;
  valid.mutable_vwap();
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_vwap()->set_mode(Analyzer::Vwap::TREND_FILTER);
  valid.mutable_vwap()->set_deviation_threshold(0.005);
  valid.mutable_vwap()->set_min_candles(10);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  valid.mutable_vwap()->set_mode(Analyzer::Vwap::MEAN_REVERSION);
  EXPECT_NO_THROW((void)load_analyzer(valid));

  Analyzer unknown_mode = valid;
  unknown_mode.mutable_vwap()->set_mode(static_cast<Analyzer::Vwap::Mode>(99));
  EXPECT_THROW((void)load_analyzer(unknown_mode), std::invalid_argument);

  for (const double bad_dev : {-0.001, QUIET_NAN, POS_INF}) {
    Analyzer bad = valid;
    bad.mutable_vwap()->set_deviation_threshold(bad_dev);
    EXPECT_THROW((void)load_analyzer(bad), std::invalid_argument);
  }

  Analyzer bad_candles = valid;
  bad_candles.mutable_vwap()->set_min_candles(-3);
  EXPECT_THROW((void)load_analyzer(bad_candles), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, RejectsUnsetLogicalKind) {
  Analyzer proto;
  proto.mutable_logical();
  EXPECT_THROW(validate_analyzer(proto), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, RejectsNestedZigZagAnywhereInTree) {
  Analyzer zig_zag;
  zig_zag.mutable_zig_zag()->set_threshold(0.05);

  Analyzer in_filter;
  *in_filter.mutable_logical()->mutable_filter()->mutable_child() = zig_zag;
  EXPECT_THROW(validate_analyzer(in_filter), std::invalid_argument);

  Analyzer in_else;
  Analyzer::Logical::Conditional* conditional =
      in_else.mutable_logical()->mutable_conditional();
  conditional->mutable_condition()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  conditional->mutable_then_analyzer()->mutable_noop();
  *conditional->mutable_else_analyzer() = zig_zag;
  EXPECT_THROW(validate_analyzer(in_else), std::invalid_argument);

  Analyzer in_condition_source;
  Analyzer::Logical::Conditional* cond_source =
      in_condition_source.mutable_logical()->mutable_conditional();
  *cond_source->mutable_condition()->mutable_decision()->mutable_source() =
      zig_zag;
  cond_source->mutable_then_analyzer()->mutable_noop();
  EXPECT_THROW(validate_analyzer(in_condition_source), std::invalid_argument);

  Analyzer in_scope_signal;
  Analyzer::Logical::Scope* scope =
      in_scope_signal.mutable_logical()->mutable_scope();
  (*scope->mutable_signals())["bad"] = zig_zag;
  scope->mutable_body()->mutable_noop();
  EXPECT_THROW(validate_analyzer(in_scope_signal), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, EnforcesMaximumDepthAndNodeLimits) {
  auto make_nested_filter = [](int depth) {
    Analyzer root;
    root.mutable_noop();
    for (int i = 1; i < depth; ++i) {
      Analyzer wrapper;
      *wrapper.mutable_logical()->mutable_filter()->mutable_child() = root;
      root = wrapper;
    }
    return root;
  };

  EXPECT_NO_THROW(validate_analyzer(make_nested_filter(MAX_ANALYZER_DEPTH)));
  EXPECT_THROW(
      validate_analyzer(make_nested_filter(MAX_ANALYZER_DEPTH + 1)),
      std::invalid_argument);

  // Condition nodes also count toward depth.
  Analyzer cond_depth_limit;
  Analyzer::Logical::Conditional* conditional =
      cond_depth_limit.mutable_logical()->mutable_conditional();
  conditional->mutable_then_analyzer()->mutable_noop();
  Analyzer::Logical::Condition* cursor = conditional->mutable_condition();
  // Root Analyzer (1) + Conditional.condition (2) + 62 Not conditions = 64.
  for (int i = 0; i < MAX_ANALYZER_DEPTH - 2; ++i) {
    cursor = cursor->mutable_not_();
  }
  cursor->set_state(Analyzer::Logical::Condition::MARKET_OPEN);
  EXPECT_NO_THROW(validate_analyzer(cond_depth_limit));

  Analyzer cond_depth_exceeded;
  Analyzer::Logical::Conditional* bad_cond =
      cond_depth_exceeded.mutable_logical()->mutable_conditional();
  bad_cond->mutable_then_analyzer()->mutable_noop();
  Analyzer::Logical::Condition* bad_cursor = bad_cond->mutable_condition();
  for (int i = 0; i < MAX_ANALYZER_DEPTH - 1; ++i) {
    bad_cursor = bad_cursor->mutable_not_();
  }
  bad_cursor->set_state(Analyzer::Logical::Condition::MARKET_OPEN);
  EXPECT_THROW(validate_analyzer(cond_depth_exceeded), std::invalid_argument);

  // Total node count limit (root Priority + 255 noop children = 256 nodes).
  Analyzer max_nodes;
  Analyzer::Logical::Priority* priority =
      max_nodes.mutable_logical()->mutable_priority();
  for (int i = 0; i < MAX_ANALYZER_NODES - 1; ++i) {
    priority->add_children()->mutable_noop();
  }
  EXPECT_NO_THROW(validate_analyzer(max_nodes));

  priority->add_children()->mutable_noop();
  EXPECT_THROW(validate_analyzer(max_nodes), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, EnforcesMaximumWindowSize) {
  Analyzer valid;
  Analyzer::Logical::Window* window = valid.mutable_logical()->mutable_window();
  window->mutable_child()->mutable_noop();
  window->set_size(MAX_WINDOW_SIZE);
  EXPECT_NO_THROW(validate_analyzer(valid));

  Analyzer too_large = valid;
  too_large.mutable_logical()->mutable_window()->set_size(MAX_WINDOW_SIZE + 1);
  EXPECT_THROW(validate_analyzer(too_large), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, RejectsUnsetConditionKind) {
  Analyzer unset_condition;
  Analyzer::Logical::Conditional* conditional =
      unset_condition.mutable_logical()->mutable_conditional();
  conditional->mutable_condition();
  conditional->mutable_then_analyzer()->mutable_noop();
  EXPECT_THROW(validate_analyzer(unset_condition), std::invalid_argument);

  Analyzer empty_else;
  Analyzer::Logical::Conditional* else_cond =
      empty_else.mutable_logical()->mutable_conditional();
  else_cond->mutable_condition()->set_state(
      Analyzer::Logical::Condition::MARKET_OPEN);
  else_cond->mutable_then_analyzer()->mutable_noop();
  else_cond->mutable_else_analyzer();
  EXPECT_THROW(validate_analyzer(empty_else), std::invalid_argument);
}

TEST(AnalyzerValidatorTest, ValidatesNegativeZeroLeafOptionsViaLoadAnalyzer) {
  Analyzer negative_zero_profit;
  negative_zero_profit.mutable_profit()->set_minimum_profit(-0.0);
  EXPECT_THROW(
      (void)load_analyzer(negative_zero_profit), std::invalid_argument);

  Analyzer negative_zero_market_hours;
  negative_zero_market_hours.mutable_market_hours()->set_open_hour(-0.0f);
  negative_zero_market_hours.mutable_market_hours()->set_close_hour(15.5f);
  negative_zero_market_hours.mutable_market_hours()->set_taper_start_hour(
      -0.0f);
  negative_zero_market_hours.mutable_market_hours()->set_buy_cutoff_hour(15.0f);
  EXPECT_NO_THROW(validate_analyzer(negative_zero_market_hours));
  EXPECT_NO_THROW((void)load_analyzer(negative_zero_market_hours));
}

} // namespace
} // namespace howling
