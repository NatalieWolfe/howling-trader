#include "data/analyzer_validator.h"

#include <cmath>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

#include "data/analyzer.pb.h"

namespace howling {
namespace {

struct validation_context {
  int total_nodes = 0;
};

void validate_period(Analyzer::Period period, std::string_view context) {
  switch (period) {
    case Analyzer::ONE:
    case Analyzer::FIVE:
    case Analyzer::TWENTY:
      return;
    case Analyzer::PERIOD_UNSPECIFIED:
      throw std::invalid_argument(
          std::format("{} period must be specified.", context));
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown {} period: {} ({}).",
              context,
              Analyzer::Period_Name(period),
              static_cast<int>(period)));
  }
}

void validate_optional_positive_double(
    double value, std::string_view field_name) {
  if (value == 0.0) return;
  if (!std::isfinite(value) || value <= 0.0) {
    throw std::invalid_argument(
        std::format("{} must be finite and positive.", field_name));
  }
}

void validate_optional_non_negative_double(
    double value, std::string_view field_name) {
  if (value == 0.0) return;
  if (!std::isfinite(value) || value < 0.0) {
    throw std::invalid_argument(
        std::format("{} must be finite and non-negative.", field_name));
  }
}

void validate_optional_positive_int(int value, std::string_view field_name) {
  if (value == 0) return;
  if (value < 0) {
    throw std::invalid_argument(
        std::format("{} must be positive.", field_name));
  }
}

void validate_atr(const Analyzer::Atr& config) {
  validate_period(config.candle_period(), "ATR");
  validate_optional_positive_int(config.period(), "ATR period");
  validate_optional_positive_int(
      config.baseline_period(), "ATR baseline_period");
  validate_optional_positive_double(
      config.high_volatility_ratio(), "ATR high_volatility_ratio");
}

void validate_bollinger(const Analyzer::Bollinger& config) {
  validate_optional_positive_double(
      config.confidence_scaler(), "Bollinger confidence_scaler");
}

void validate_cmf(const Analyzer::Cmf& config) {
  validate_period(config.period(), "CMF");
  validate_optional_positive_int(
      config.lookback_periods(), "CMF lookback_periods");
  if (config.threshold() != 0.0 &&
      (!std::isfinite(config.threshold()) || config.threshold() < 0.0 ||
       config.threshold() >= 1.0)) {
    throw std::invalid_argument("CMF threshold must be in [0.0, 1.0).");
  }
  validate_optional_positive_double(
      config.confidence_scaler(), "CMF confidence_scaler");
}

void validate_ema_ribbon(const Analyzer::EmaRibbon& config) {
  validate_period(config.candle_period(), "EmaRibbon");
  if (!config.periods().empty()) {
    if (config.periods_size() < 2) {
      throw std::invalid_argument(
          "EmaRibbon requires at least two periods when specified.");
    }
    std::unordered_set<int> seen_periods;
    seen_periods.reserve(static_cast<std::size_t>(config.periods_size()));
    for (int period_length : config.periods()) {
      if (period_length <= 0) {
        throw std::invalid_argument("EmaRibbon periods must be positive.");
      }
      if (!seen_periods.insert(period_length).second) {
        throw std::invalid_argument(
            std::format(
                "EmaRibbon periods must be unique; duplicate period {}.",
                period_length));
      }
    }
  }
  validate_optional_non_negative_double(
      config.min_spread_ratio(), "EmaRibbon min_spread_ratio");
  validate_optional_positive_double(
      config.confidence_scaler(), "EmaRibbon confidence_scaler");
}

void validate_gap_momentum(const Analyzer::GapMomentum& config) {
  validate_optional_positive_double(
      config.momentum_gap_threshold(), "GapMomentum momentum_gap_threshold");
  validate_optional_positive_double(
      config.fill_gap_threshold(), "GapMomentum fill_gap_threshold");
  validate_optional_positive_double(
      config.high_relative_volume(), "GapMomentum high_relative_volume");
  validate_optional_positive_double(
      config.low_relative_volume(), "GapMomentum low_relative_volume");
  validate_optional_positive_int(
      config.opening_window_minutes(), "GapMomentum opening_window_minutes");
  validate_optional_positive_int(
      config.active_window_minutes(), "GapMomentum active_window_minutes");
  validate_optional_positive_int(
      config.volume_baseline_days(), "GapMomentum volume_baseline_days");

  const int opening_window_minutes = config.opening_window_minutes() != 0
      ? config.opening_window_minutes()
      : 5;
  const int active_window_minutes =
      config.active_window_minutes() != 0 ? config.active_window_minutes() : 90;
  if (active_window_minutes < opening_window_minutes) {
    throw std::invalid_argument(
        "GapMomentum active_window_minutes must be at least "
        "opening_window_minutes.");
  }
}

void validate_macd(const Analyzer::Macd& config) {
  validate_period(config.period(), "MACD");
  validate_optional_positive_double(
      config.crossover_scaler(), "MACD crossover_scaler");
}

void validate_market_hours(const Analyzer::MarketHours& config) {
  const double open_hour = config.open_hour() != 0.0f
      ? static_cast<double>(config.open_hour())
      : 10.0;
  const double close_hour = config.close_hour() != 0.0f
      ? static_cast<double>(config.close_hour())
      : 15.5;
  const double taper_start_hour = config.has_taper_start_hour()
      ? static_cast<double>(config.taper_start_hour())
      : 14.0;
  const double buy_cutoff_hour = config.has_buy_cutoff_hour()
      ? static_cast<double>(config.buy_cutoff_hour())
      : 15.0;

  if (!std::isfinite(open_hour) || !std::isfinite(close_hour) ||
      !std::isfinite(taper_start_hour) || !std::isfinite(buy_cutoff_hour)) {
    throw std::invalid_argument("MarketHours hours must be finite.");
  }
  if (open_hour < 0.0 || open_hour >= 24.0 || close_hour <= 0.0 ||
      close_hour > 24.0 || open_hour >= close_hour) {
    throw std::invalid_argument(
        "MarketHours must satisfy 0.0 <= open_hour < close_hour <= 24.0.");
  }
  if (taper_start_hour < 0.0 || taper_start_hour > buy_cutoff_hour ||
      buy_cutoff_hour > 24.0) {
    throw std::invalid_argument(
        "MarketHours must satisfy "
        "0.0 <= taper_start_hour <= buy_cutoff_hour <= 24.0.");
  }
}

void validate_pivot_points(const Analyzer::PivotPoints& config) {
  if (config.proximity_threshold() != 0.0 &&
      (!std::isfinite(config.proximity_threshold()) ||
       config.proximity_threshold() <= 0.0 ||
       config.proximity_threshold() >= 1.0)) {
    throw std::invalid_argument(
        "PivotPoints proximity_threshold must be in (0.0, 1.0).");
  }
  validate_optional_positive_double(
      config.confidence_scaler(), "PivotPoints confidence_scaler");
  if (config.major_confidence() != 0.0 &&
      (!std::isfinite(config.major_confidence()) ||
       config.major_confidence() <= 0.0 || config.major_confidence() > 1.0)) {
    throw std::invalid_argument(
        "PivotPoints major_confidence must be in (0.0, 1.0].");
  }
  if (config.minor_confidence() != 0.0 &&
      (!std::isfinite(config.minor_confidence()) ||
       config.minor_confidence() <= 0.0 || config.minor_confidence() > 1.0)) {
    throw std::invalid_argument(
        "PivotPoints minor_confidence must be in (0.0, 1.0].");
  }
}

void validate_profit(const Analyzer::Profit& config) {
  if (config.has_minimum_profit() &&
      (!std::isfinite(config.minimum_profit()) ||
       config.minimum_profit() <= 0.0)) {
    throw std::invalid_argument(
        "Profit minimum_profit must be finite and positive.");
  }
  if (config.has_confidence_scaler() &&
      (!std::isfinite(config.confidence_scaler()) ||
       config.confidence_scaler() <= 0.0)) {
    throw std::invalid_argument(
        "Profit confidence_scaler must be finite and positive.");
  }
}

void validate_rsi(const Analyzer::Rsi& config) {
  validate_period(config.candle_period(), "RSI");
  validate_optional_positive_int(config.period(), "RSI period");
  const double oversold =
      config.oversold_threshold() != 0.0 ? config.oversold_threshold() : 30.0;
  const double overbought = config.overbought_threshold() != 0.0
      ? config.overbought_threshold()
      : 70.0;
  if (!std::isfinite(oversold) || !std::isfinite(overbought) ||
      !(0.0 < oversold && oversold < overbought && overbought < 100.0)) {
    throw std::invalid_argument(
        "RSI thresholds must satisfy 0.0 < oversold < overbought < 100.0.");
  }
}

void validate_vwap(const Analyzer::Vwap& config) {
  switch (config.mode()) {
    case Analyzer::Vwap::MODE_UNSPECIFIED:
    case Analyzer::Vwap::TREND_FILTER:
    case Analyzer::Vwap::MEAN_REVERSION:
      break;
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown VWAP mode: {} ({}).",
              Analyzer::Vwap::Mode_Name(config.mode()),
              static_cast<int>(config.mode())));
  }
  validate_optional_non_negative_double(
      config.deviation_threshold(), "Vwap deviation_threshold");
  validate_optional_positive_int(config.min_candles(), "Vwap min_candles");
}

void validate_node(
    const Analyzer& analyzer_proto, int depth, validation_context& context) {
  if (depth > MAX_ANALYZER_DEPTH) {
    throw std::invalid_argument(
        std::format(
            "Analyzer tree depth {} exceeds maximum {}.",
            depth,
            MAX_ANALYZER_DEPTH));
  }
  ++context.total_nodes;
  if (context.total_nodes > MAX_ANALYZER_NODES) {
    throw std::invalid_argument(
        std::format(
            "Analyzer node count exceeds maximum {}.", MAX_ANALYZER_NODES));
  }

  switch (analyzer_proto.type_case()) {
    case Analyzer::kNoop:
    case Analyzer::kHowling:
      return;
    case Analyzer::kZigZag:
      throw std::invalid_argument(
          "ZigZag analyzer is not supported without full history.");
    case Analyzer::kAtr:
      validate_atr(analyzer_proto.atr());
      return;
    case Analyzer::kBollinger:
      validate_bollinger(analyzer_proto.bollinger());
      return;
    case Analyzer::kCmf:
      validate_cmf(analyzer_proto.cmf());
      return;
    case Analyzer::kEmaRibbon:
      validate_ema_ribbon(analyzer_proto.ema_ribbon());
      return;
    case Analyzer::kGapMomentum:
      validate_gap_momentum(analyzer_proto.gap_momentum());
      return;
    case Analyzer::kMacd:
      validate_macd(analyzer_proto.macd());
      return;
    case Analyzer::kMarketHours:
      validate_market_hours(analyzer_proto.market_hours());
      return;
    case Analyzer::kPivotPoints:
      validate_pivot_points(analyzer_proto.pivot_points());
      return;
    case Analyzer::kProfit:
      validate_profit(analyzer_proto.profit());
      return;
    case Analyzer::kRsi:
      validate_rsi(analyzer_proto.rsi());
      return;
    case Analyzer::kVwap:
      validate_vwap(analyzer_proto.vwap());
      return;
    case Analyzer::TYPE_NOT_SET:
      throw std::invalid_argument("Analyzer type must be specified.");
    default:
      throw std::invalid_argument(
          std::format(
              "Unknown analyzer type: {} ({}).",
              Analyzer::Type_Name(
                  static_cast<Analyzer::Type>(analyzer_proto.type_case())),
              static_cast<int>(analyzer_proto.type_case())));
  }
}

} // namespace

void validate_analyzer(const Analyzer& analyzer_proto) {
  validation_context context;
  validate_node(analyzer_proto, /*depth=*/1, context);
}

} // namespace howling
