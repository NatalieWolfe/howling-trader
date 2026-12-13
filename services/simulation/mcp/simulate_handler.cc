#include "services/simulation/mcp/simulate_handler.h"

#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "google/protobuf/descriptor.h"
#include "services/mcp/tool_handler.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "json/value.h"

namespace howling::simulation_mcp {
namespace {

Json::Value make_enum_schema(
    const google::protobuf::EnumDescriptor* descriptor,
    int unspecified_number,
    std::string_view description) {
  Json::Value values(Json::arrayValue);
  for (int i = 0; i < descriptor->value_count(); ++i) {
    const google::protobuf::EnumValueDescriptor* value = descriptor->value(i);
    if (value->number() != unspecified_number) {
      values.append(std::string(value->name()));
    }
  }
  Json::Value schema(Json::objectValue);
  schema["type"] = "string";
  schema["enum"] = std::move(values);
  schema["description"] = std::string(description);
  return schema;
}

Json::Value
make_scalar_schema(std::string_view json_type, std::string_view description) {
  Json::Value schema(Json::objectValue);
  schema["type"] = std::string(json_type);
  schema["description"] = std::string(description);
  return schema;
}

Json::Value
make_object_schema(Json::Value properties, std::string_view description) {
  Json::Value schema(Json::objectValue);
  schema["type"] = "object";
  schema["additionalProperties"] = false;
  schema["properties"] = std::move(properties);
  schema["description"] = std::string(description);
  return schema;
}

Json::Value make_period_schema(std::string_view description) {
  return make_enum_schema(
      Analyzer::Period_descriptor(), Analyzer::PERIOD_UNSPECIFIED, description);
}

Json::Value make_analyzer_schema() {
  Json::Value variants(Json::objectValue);

  {
    Json::Value fields(Json::objectValue);
    fields["period"] =
        make_scalar_schema("integer", "Wilder RMA smoothing period in bars.");
    fields["baselinePeriod"] = make_scalar_schema(
        "integer", "Number of recent ATR samples in the historical baseline.");
    fields["highVolatilityRatio"] = make_scalar_schema(
        "number",
        "Ratio of current ATR to baseline ATR that triggers a HOLD decision.");
    fields["candlePeriod"] = make_period_schema(
        "Required aggregation candle timeframe to evaluate ATR on.");
    variants["atr"] = make_object_schema(
        std::move(fields), "Average True Range volatility filter analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["confidenceScaler"] = make_scalar_schema(
        "number",
        "Multiplier applied to standard-deviation distance beyond the 2-stddev "
        "Bollinger band.");
    variants["bollinger"] = make_object_schema(
        std::move(fields), "Bollinger Bands mean-reversion analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["period"] =
        make_period_schema("Required aggregation period to sample.");
    fields["lookbackPeriods"] = make_scalar_schema(
        "integer", "Number of bars in the rolling lookback window.");
    fields["threshold"] = make_scalar_schema(
        "number", "Deadzone threshold around zero in [0.0, 1.0).");
    fields["confidenceScaler"] = make_scalar_schema(
        "number", "Multiplier applied to signal magnitude for confidence.");
    fields["enableDivergenceCheck"] = make_scalar_schema(
        "boolean", "Enable bearish price-vs-CMF divergence detection.");
    variants["cmf"] = make_object_schema(
        std::move(fields), "Chaikin Money Flow volume-weighted analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    Json::Value periods(Json::objectValue);
    periods["type"] = "array";
    periods["items"] =
        make_scalar_schema("integer", "EMA smoothing period in bars.");
    periods["description"] = "EMA periods forming the ribbon.";
    fields["periods"] = std::move(periods);
    fields["minSpreadRatio"] = make_scalar_schema(
        "number",
        "Minimum relative spread between fastest and slowest EMAs required for "
        "a directional signal.");
    fields["confidenceScaler"] = make_scalar_schema(
        "number", "Scales relative ribbon spread into signal confidence.");
    fields["candlePeriod"] = make_period_schema(
        "Required candle aggregation period used to feed the EMA ribbon.");
    variants["emaRibbon"] = make_object_schema(
        std::move(fields), "Exponential Moving Average ribbon trend analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["momentumGapThreshold"] = make_scalar_schema(
        "number",
        "Minimum overnight gap percentage for Gap and Go momentum signals.");
    fields["fillGapThreshold"] = make_scalar_schema(
        "number",
        "Minimum overnight gap percentage for Gap Fill mean-reversion "
        "signals.");
    fields["highRelativeVolume"] = make_scalar_schema(
        "number",
        "Minimum relative opening volume required for Gap and Go signals.");
    fields["lowRelativeVolume"] = make_scalar_schema(
        "number", "Maximum relative opening volume for Gap Fill signals.");
    fields["openingWindowMinutes"] = make_scalar_schema(
        "integer", "Duration in minutes of the initial opening range window.");
    fields["activeWindowMinutes"] = make_scalar_schema(
        "integer",
        "Duration in minutes after market open during which signals are "
        "active.");
    fields["volumeBaselineDays"] = make_scalar_schema(
        "integer",
        "Number of prior trading days used for the opening-window volume "
        "baseline.");
    variants["gapMomentum"] = make_object_schema(
        std::move(fields), "Overnight gap momentum and gap-fill analyzer.");
  }

  variants["howling"] = make_object_schema(
      Json::Value(Json::objectValue),
      "Default composite Howling trading strategy analyzer.");

  {
    Json::Value fields(Json::objectValue);
    fields["period"] =
        make_period_schema("Aggregation period used to compute MACD.");
    fields["crossoverScaler"] = make_scalar_schema(
        "number", "Scaling factor applied to MACD crossover magnitude.");
    variants["macd"] = make_object_schema(
        std::move(fields),
        "Moving Average Convergence Divergence momentum analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["openHour"] = make_scalar_schema(
        "number", "Opening hour in 24-hour format (e.g. 9.5 for 9:30 AM).");
    fields["closeHour"] = make_scalar_schema(
        "number", "Closing hour in 24-hour format (e.g. 15.5 for 3:30 PM).");
    variants["marketHours"] = make_object_schema(
        std::move(fields), "Trading session market-hours gate analyzer.");
  }

  variants["noop"] = make_object_schema(
      Json::Value(Json::objectValue),
      "No-op analyzer that always emits HOLD decisions.");

  {
    Json::Value fields(Json::objectValue);
    fields["proximityThreshold"] = make_scalar_schema(
        "number", "Fractional proximity band around a pivot level in (0, 1).");
    fields["confidenceScaler"] = make_scalar_schema(
        "number",
        "Confidence scaling factor applied to base level confidences.");
    fields["majorConfidence"] = make_scalar_schema(
        "number", "Base confidence for major levels (R2 and S2) in (0, 1].");
    fields["minorConfidence"] = make_scalar_schema(
        "number", "Base confidence for minor levels (R1 and S1) in (0, 1].");
    variants["pivotPoints"] = make_object_schema(
        std::move(fields),
        "Floor-trader pivot points support/resistance analyzer.");
  }

  variants["profit"] = make_object_schema(
      Json::Value(Json::objectValue), "Profit-taking exit analyzer.");

  {
    Json::Value fields(Json::objectValue);
    fields["period"] =
        make_scalar_schema("integer", "Wilder RMA smoothing period in bars.");
    fields["oversoldThreshold"] = make_scalar_schema(
        "number", "RSI level below which a BUY/HOLD signal is emitted.");
    fields["overboughtThreshold"] = make_scalar_schema(
        "number", "RSI level above which a SELL/HOLD signal is emitted.");
    fields["candlePeriod"] = make_period_schema(
        "Required aggregation candle timeframe to evaluate RSI on.");
    variants["rsi"] = make_object_schema(
        std::move(fields), "Relative Strength Index oscillator analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["mode"] = make_enum_schema(
        Analyzer::Vwap::Mode_descriptor(),
        Analyzer::Vwap::MODE_UNSPECIFIED,
        "VWAP signal generation mode.");
    fields["deviationThreshold"] = make_scalar_schema(
        "number",
        "Minimum relative deviation from VWAP for signal generation.");
    fields["minCandles"] = make_scalar_schema(
        "integer",
        "Minimum number of session candles required before emitting signals.");
    fields["includeExtendedHours"] = make_scalar_schema(
        "boolean",
        "Whether to include pre-market and after-hours candles in VWAP.");
    variants["vwap"] = make_object_schema(
        std::move(fields), "Volume-Weighted Average Price analyzer.");
  }

  {
    Json::Value fields(Json::objectValue);
    fields["threshold"] = make_scalar_schema(
        "number", "Minimum relative swing threshold for ZigZag reversals.");
    variants["zigZag"] = make_object_schema(
        std::move(fields), "ZigZag swing-reversal analyzer.");
  }

  Json::Value analyzer_schema = make_object_schema(
      std::move(variants),
      "Analyzer configuration specifying exactly one strategy variant.");
  analyzer_schema["minProperties"] = 1;
  analyzer_schema["maxProperties"] = 1;
  return analyzer_schema;
}

} // namespace

simulate_handler::simulate_handler(
    SimulationService::StubInterface& stub, simulate_handler_options options)
    : _stub(stub), _options(options) {
  if (_options.rpc_timeout < std::chrono::milliseconds::zero()) {
    throw std::invalid_argument("rpc_timeout must not be negative.");
  }
}

std::string_view simulate_handler::name() const {
  return "simulate";
}

std::string_view simulate_handler::description() const {
  return "Run a historical trading simulation for a symbol, analyzer, time "
         "range, and initial balance using ProtoJSON "
         "SimulateRequest/SimulateResponse.";
}

Json::Value simulate_handler::input_schema() const {
  Json::Value properties(Json::objectValue);
  properties["symbol"] = make_enum_schema(
      stock::Symbol_descriptor(),
      stock::SYMBOL_UNSPECIFIED,
      "Stock symbol enum name.");
  properties["analyzer"] = make_analyzer_schema();
  properties["startAt"] = make_scalar_schema(
      "string",
      "Inclusive simulation start timestamp in RFC 3339 format (e.g. "
      "2026-03-15T14:00:00Z).");
  properties["startAt"]["format"] = "date-time";
  properties["endAt"] = make_scalar_schema(
      "string",
      "Inclusive simulation end timestamp in RFC 3339 format (e.g. "
      "2026-03-15T20:00:00Z).");
  properties["endAt"]["format"] = "date-time";
  properties["initialBalance"] = make_scalar_schema(
      "number", "Starting simulation cash balance. Must be positive.");
  properties["initialBalance"]["exclusiveMinimum"] = 0;

  Json::Value required(Json::arrayValue);
  required.append("symbol");
  required.append("analyzer");
  required.append("startAt");
  required.append("endAt");
  required.append("initialBalance");

  Json::Value schema(Json::objectValue);
  schema["type"] = "object";
  schema["properties"] = std::move(properties);
  schema["required"] = std::move(required);
  schema["additionalProperties"] = false;
  return schema;
}

mcp::tool_annotations simulate_handler::annotations() const {
  return mcp::tool_annotations{
      .read_only_hint = true,
      .destructive_hint = false,
      .idempotent_hint = true,
      .open_world_hint = false,
  };
}

mcp::tool_result simulate_handler::call(const Json::Value& /*arguments*/) {
  throw std::logic_error("simulate_handler::call() is not implemented");
}

} // namespace howling::simulation_mcp
