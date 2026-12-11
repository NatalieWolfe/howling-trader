#include <chrono>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/strings/str_replace.h"
#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "environment/runfiles.h"
#include "environment/runfiles_init.h"
#include "files/files.h"
#include "google/protobuf/descriptor.h"
#include "google/protobuf/duration.pb.h"
#include "google/protobuf/timestamp.pb.h"
#include "libpq/libpq-fe.h"
#include "services/db/environment.h"
#include "services/db/pg/connection.h"
#include "services/db/pg/connection_options.h"
#include "services/db/pg/query.h"
#include "services/db/postgres_database.h"
#include "services/mock_security.h"
#include "strings/json.h"
#include "time/conversion.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling {
namespace {

using ::google::protobuf::EnumDescriptor;
using ::google::protobuf::EnumValueDescriptor;
using ::std::chrono::duration_cast;
using ::std::chrono::hours;
using ::std::chrono::milliseconds;
using ::std::chrono::minutes;
using ::std::chrono::seconds;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::testing::ContainerEq;

constexpr std::string_view DASHBOARD_RUNFILE =
    "howling-trader/grafana/dashboards/candlestick.json";

struct ohlcv_bar {
  system_clock::time_point time;
  double open = 0.0;
  double high = 0.0;
  double low = 0.0;
  double close = 0.0;
  int64_t volume = 0;
};

/**
 * @brief Converts a system_clock time_point to epoch milliseconds.
 */
int64_t to_epoch_ms(system_clock::time_point point) {
  return duration_cast<milliseconds>(point.time_since_epoch()).count();
}

/**
 * @brief Builds a UTC timestamp from year/month/day and hour/minute offsets.
 */
system_clock::time_point utc_time(
    int year,
    unsigned month,
    unsigned day,
    int hour = 0,
    int minute = 0,
    int second = 0) {
  sys_days date{
      std::chrono::year{year} / std::chrono::month{month} /
      std::chrono::day{day}};
  return date + hours{hour} + minutes{minute} + seconds{second};
}

/**
 * @brief Loads the parsed candlestick dashboard JSON from Bazel runfiles.
 */
Json::Value load_dashboard() {
  return to_json(files::read_file(runfile(DASHBOARD_RUNFILE)));
}

/**
 * @brief Extracts the symbol template query SQL from the dashboard JSON.
 */
std::string load_symbol_sql() {
  Json::Value dashboard = load_dashboard();
  for (const Json::Value& item : dashboard["templating"]["list"]) {
    if (item["name"].asString() == "symbol") {
      return item["query"].asString();
    }
  }
  return "";
}

/**
 * @brief Extracts the panel candlestick rawSql query from the dashboard JSON.
 */
std::string load_candlestick_sql() {
  Json::Value dashboard = load_dashboard();
  return dashboard["panels"][0]["targets"][0]["rawSql"].asString();
}

/**
 * @brief Substitutes Grafana template and time-range variables in rawSql.
 */
std::string substitute_grafana_vars(
    std::string_view raw_sql,
    stock::Symbol symbol,
    std::string_view bucket,
    system_clock::time_point window_start,
    system_clock::time_point window_end) {
  return absl::StrReplaceAll(
      raw_sql,
      {
          {"${symbol}", std::to_string(static_cast<int>(symbol))},
          {"${bucket}", bucket},
          {"$__from", std::to_string(to_epoch_ms(window_start))},
          {"$__to", std::to_string(to_epoch_ms(window_end))},
      });
}

/**
 * @brief Recursively collects plan nodes matching a relation or node type.
 */
void collect_plan_nodes(
    const Json::Value& plan,
    std::vector<std::string>& node_summaries,
    bool& has_seq_scan_on_target,
    std::set<std::string>& scanned_indexes) {
  std::string node_type = plan["Node Type"].asString();
  std::string relation = plan["Relation Name"].asString();
  std::string index_name = plan["Index Name"].asString();
  node_summaries.push_back(
      std::format("{}({}/{})", node_type, relation, index_name));

  if (node_type == "Seq Scan" &&
      (relation == "market" || relation == "candles")) {
    has_seq_scan_on_target = true;
  }
  if (!index_name.empty()) { scanned_indexes.insert(index_name); }
  for (const Json::Value& child : plan["Plans"]) {
    collect_plan_nodes(
        child, node_summaries, has_seq_scan_on_target, scanned_indexes);
  }
}

class CandlestickQueryTest : public testing::Test {
protected:
  void SetUp() override {
    postgres_options options{
        .host = absl::GetFlag(FLAGS_pg_host),
        .port = absl::GetFlag(FLAGS_pg_port),
        .user = absl::GetFlag(FLAGS_pg_user),
        .password = absl::GetFlag(FLAGS_pg_password),
        .dbname = absl::GetFlag(FLAGS_pg_database),
        .sslmode = postgres_ssl_mode::DISABLE};
    _db = std::make_unique<postgres_database>(_mock_security, options);
    _db->upgrade_schema("").get();
    _conn = pg::connect(options);
    pg::execute(*_conn, "TRUNCATE candles, market, trades, auth_tokens;");

    _symbol_sql = load_symbol_sql();
    _candlestick_sql = load_candlestick_sql();
    ASSERT_FALSE(_symbol_sql.empty());
    ASSERT_FALSE(_candlestick_sql.empty());
  }

  void save_candle(
      stock::Symbol symbol,
      system_clock::time_point opened_at,
      double open,
      double high,
      double low,
      double close,
      int64_t volume) {
    Candle candle;
    candle.set_open(open);
    candle.set_high(high);
    candle.set_low(low);
    candle.set_close(close);
    candle.set_volume(volume);
    *candle.mutable_opened_at() = to_proto(opened_at);
    *candle.mutable_duration() = to_proto(minutes{1});
    _db->save(symbol, candle).get();
  }

  void save_market_tick(
      stock::Symbol symbol,
      system_clock::time_point emitted_at,
      double last,
      int64_t last_lots) {
    Market tick;
    tick.set_symbol(symbol);
    tick.set_bid(last > 0.0 ? last - 0.01 : 100.0);
    tick.set_bid_lots(10);
    tick.set_ask(last > 0.0 ? last + 0.01 : 100.05);
    tick.set_ask_lots(10);
    tick.set_last(last);
    tick.set_last_lots(last_lots);
    *tick.mutable_emitted_at() = to_proto(emitted_at);
    _db->save(tick).get();
  }

  std::vector<ohlcv_bar> run_candlestick_query(
      stock::Symbol symbol,
      std::string_view bucket,
      system_clock::time_point window_start,
      system_clock::time_point window_end) {
    std::string sql = substitute_grafana_vars(
        _candlestick_sql, symbol, bucket, window_start, window_end);
    pg::query q{*_conn, sql};
    std::vector<ohlcv_bar> bars;
    while (q.step()) {
      ohlcv_bar bar;
      q.read_all(bar.time, bar.open, bar.high, bar.low, bar.close, bar.volume);
      bars.push_back(bar);
    }
    return bars;
  }

  system_clock::time_point db_current_minute() {
    system_clock::time_point current_minute;
    pg::execute_read(
        *_conn,
        "SELECT date_trunc('minute', NOW() AT TIME ZONE 'UTC') AT TIME ZONE "
        "'UTC'",
        current_minute);
    return current_minute;
  }

  void wait_past_minute_rollover_guard() {
    int32_t second_of_minute = 0;
    pg::execute_read(
        *_conn,
        "SELECT EXTRACT(SECOND FROM NOW() AT TIME ZONE 'UTC')::INT",
        second_of_minute);
    if (second_of_minute >= 55) {
      std::this_thread::sleep_for(seconds{61 - second_of_minute});
    }
  }

  Json::Value run_explain_analyze(std::string_view sql, bool disable_seqscan) {
    if (disable_seqscan) {
      pg::execute(*_conn, "BEGIN;");
      pg::execute(*_conn, "SET LOCAL enable_seqscan = off;");
    }
    std::string explain_sql =
        std::format("EXPLAIN (ANALYZE, FORMAT JSON) {}", sql);
    PGresult* res = PQexec(_conn.get(), explain_sql.c_str());
    EXPECT_EQ(PQresultStatus(res), PGRES_TUPLES_OK)
        << PQerrorMessage(_conn.get());
    std::string raw_json;
    if (PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1) {
      raw_json = PQgetvalue(res, 0, 0);
    }
    PQclear(res);
    if (disable_seqscan) { pg::execute(*_conn, "ROLLBACK;"); }
    return to_json(raw_json);
  }

  mock_security_client _mock_security;
  std::unique_ptr<postgres_database> _db;
  pg::unique_conn _conn;
  std::string _symbol_sql;
  std::string _candlestick_sql;
};

TEST_F(CandlestickQueryTest, SymbolVariableMatchesActiveStockProto) {
  std::map<int32_t, std::string> expected_symbols;
  const EnumDescriptor* descriptor = stock::Symbol_descriptor();
  for (int i = 0; i < descriptor->value_count(); ++i) {
    const EnumValueDescriptor* value = descriptor->value(i);
    if (value->number() > 0) {
      expected_symbols.emplace(value->number(), value->name());
    }
  }

  pg::query q{*_conn, _symbol_sql};
  std::map<int32_t, std::string> actual_symbols;
  while (q.step()) {
    int32_t id = 0;
    std::string name;
    q.read_all(id, name);
    actual_symbols.emplace(id, std::move(name));
  }

  EXPECT_THAT(actual_symbols, ContainerEq(expected_symbols));
}

TEST_F(CandlestickQueryTest, ManualBucketsComputeExactOhlcvAndUtcAlignment) {
  // Seed 1-minute candles across 2026-01-15 and 2026-01-16 UTC.
  save_candle(stock::NVDA, utc_time(2026, 1, 15, 14, 0), 100, 104, 98, 102, 10);
  save_candle(
      stock::NVDA, utc_time(2026, 1, 15, 14, 1), 102, 110, 101, 108, 20);
  save_candle(stock::NVDA, utc_time(2026, 1, 15, 14, 4), 108, 109, 95, 99, 15);
  save_candle(stock::NVDA, utc_time(2026, 1, 15, 14, 7), 99, 103, 97, 101, 12);
  save_candle(
      stock::NVDA, utc_time(2026, 1, 15, 14, 18), 101, 107, 100, 106, 8);
  save_candle(
      stock::NVDA, utc_time(2026, 1, 15, 14, 22), 106, 112, 105, 111, 9);
  save_candle(
      stock::NVDA, utc_time(2026, 1, 15, 15, 10), 111, 115, 109, 114, 6);
  save_candle(stock::NVDA, utc_time(2026, 1, 16, 1, 0), 114, 120, 113, 119, 30);

  struct manual_case {
    std::string_view bucket;
    system_clock::time_point start;
    system_clock::time_point end;
    std::vector<ohlcv_bar> expected;
  };

  const std::vector<manual_case> cases = {
      {
          "1m",
          utc_time(2026, 1, 15, 14, 0),
          utc_time(2026, 1, 15, 14, 4),
          {
              {utc_time(2026, 1, 15, 14, 0), 100, 104, 98, 102, 10},
              {utc_time(2026, 1, 15, 14, 1), 102, 110, 101, 108, 20},
              {utc_time(2026, 1, 15, 14, 4), 108, 109, 95, 99, 15},
          },
      },
      {
          // Start mid-bucket at 14:02:30 to verify leftmost date_bin snapping.
          "5m",
          utc_time(2026, 1, 15, 14, 2, 30),
          utc_time(2026, 1, 15, 14, 10),
          {
              {utc_time(2026, 1, 15, 14, 0), 100, 110, 95, 99, 45},
              {utc_time(2026, 1, 15, 14, 5), 99, 103, 97, 101, 12},
          },
      },
      {
          "15m",
          utc_time(2026, 1, 15, 14, 0),
          utc_time(2026, 1, 15, 14, 25),
          {
              {utc_time(2026, 1, 15, 14, 0), 100, 110, 95, 101, 57},
              {utc_time(2026, 1, 15, 14, 15), 101, 112, 100, 111, 17},
          },
      },
      {
          "20m",
          utc_time(2026, 1, 15, 14, 0),
          utc_time(2026, 1, 15, 14, 25),
          {
              {utc_time(2026, 1, 15, 14, 0), 100, 110, 95, 106, 65},
              {utc_time(2026, 1, 15, 14, 20), 106, 112, 105, 111, 9},
          },
      },
      {
          "1h",
          utc_time(2026, 1, 15, 14, 0),
          utc_time(2026, 1, 15, 15, 30),
          {
              {utc_time(2026, 1, 15, 14, 0), 100, 112, 95, 111, 74},
              {utc_time(2026, 1, 15, 15, 0), 111, 115, 109, 114, 6},
          },
      },
      {
          "1d",
          utc_time(2026, 1, 15, 0, 0),
          utc_time(2026, 1, 16, 12, 0),
          {
              {utc_time(2026, 1, 15, 0, 0), 100, 115, 95, 114, 80},
              {utc_time(2026, 1, 16, 0, 0), 114, 120, 113, 119, 30},
          },
      },
  };

  for (const manual_case& test_case : cases) {
    SCOPED_TRACE(std::string{test_case.bucket});
    std::vector<ohlcv_bar> bars = run_candlestick_query(
        stock::NVDA, test_case.bucket, test_case.start, test_case.end);
    ASSERT_EQ(bars.size(), test_case.expected.size());
    for (size_t i = 0; i < bars.size(); ++i) {
      EXPECT_EQ(bars[i].time, test_case.expected[i].time);
      EXPECT_DOUBLE_EQ(bars[i].open, test_case.expected[i].open);
      EXPECT_DOUBLE_EQ(bars[i].high, test_case.expected[i].high);
      EXPECT_DOUBLE_EQ(bars[i].low, test_case.expected[i].low);
      EXPECT_DOUBLE_EQ(bars[i].close, test_case.expected[i].close);
      EXPECT_EQ(bars[i].volume, test_case.expected[i].volume);
    }
  }
}

TEST_F(CandlestickQueryTest, AutoBucketSwitchesGranularityAcrossThresholds) {
  // Anchor at 2026-01-10 00:00:00Z (aligned to 1m, 5m, 20m, 1h, and 1d).
  const system_clock::time_point anchor = utc_time(2026, 1, 10, 0, 0);
  save_candle(stock::AAPL, anchor, 10, 11, 9, 10, 1);
  save_candle(stock::AAPL, anchor + minutes{1}, 11, 12, 10, 11, 2);
  save_candle(stock::AAPL, anchor + minutes{5}, 12, 13, 11, 12, 3);
  save_candle(stock::AAPL, anchor + minutes{20}, 13, 14, 12, 13, 4);
  save_candle(stock::AAPL, anchor + hours{1}, 14, 15, 13, 14, 5);
  save_candle(stock::AAPL, anchor + hours{24}, 15, 16, 14, 15, 6);

  struct auto_case {
    std::string label;
    hours window_width;
    system_clock::time_point window_end;
    std::vector<system_clock::time_point> expected_times;
  };

  const std::vector<auto_case> cases = {
      {
          "<=4h -> 1m",
          hours{4},
          anchor + hours{2},
          {
              anchor,
              anchor + minutes{1},
              anchor + minutes{5},
              anchor + minutes{20},
              anchor + hours{1},
          },
      },
      {
          "6h (<=12h) -> 5m",
          hours{6},
          anchor + hours{2},
          {anchor,
           anchor + minutes{5},
           anchor + minutes{20},
           anchor + hours{1}},
      },
      {
          "12h (<=12h) -> 5m",
          hours{12},
          anchor + hours{2},
          {anchor,
           anchor + minutes{5},
           anchor + minutes{20},
           anchor + hours{1}},
      },
      {
          "24h (<=2d) -> 20m",
          hours{24},
          anchor + hours{2},
          {anchor, anchor + minutes{20}, anchor + hours{1}},
      },
      {
          "48h (<=2d) -> 20m",
          hours{48},
          anchor + hours{2},
          {anchor, anchor + minutes{20}, anchor + hours{1}},
      },
      {
          "7d (<=7d) -> 1h",
          hours{24 * 7},
          anchor + hours{25},
          {anchor, anchor + hours{1}, anchor + hours{24}},
      },
      {
          "8d (>7d) -> 1d",
          hours{24 * 8},
          anchor + hours{25},
          {anchor, anchor + hours{24}},
      },
  };

  for (const auto_case& test_case : cases) {
    SCOPED_TRACE(test_case.label);
    std::vector<ohlcv_bar> bars = run_candlestick_query(
        stock::AAPL,
        "auto",
        test_case.window_end - test_case.window_width,
        test_case.window_end);
    std::vector<system_clock::time_point> actual_times;
    for (const ohlcv_bar& bar : bars) actual_times.push_back(bar.time);
    EXPECT_EQ(actual_times, test_case.expected_times);
  }
}

TEST_F(CandlestickQueryTest, LiveMinuteBackfillAndFinalizedPrecedence) {
  wait_past_minute_rollover_guard();
  const system_clock::time_point current_minute = db_current_minute();
  const system_clock::time_point prev_minute = current_minute - minutes{1};
  const system_clock::time_point window_start = current_minute - hours{1};
  const system_clock::time_point window_end = current_minute + seconds{59};

  // 1. Live current_minute backfill ignoring last = 0.0 bid/ask ticks.
  save_market_tick(stock::NVDA, current_minute + seconds{5}, 0.0, 50);
  save_market_tick(stock::NVDA, current_minute + seconds{10}, 100.0, 10);
  save_market_tick(stock::NVDA, current_minute + seconds{20}, 105.0, 20);
  save_market_tick(stock::NVDA, current_minute + seconds{30}, 98.0, 5);
  save_market_tick(stock::NVDA, current_minute + seconds{40}, 102.0, 15);
  save_market_tick(stock::NVDA, current_minute + seconds{50}, 0.0, 99);

  std::vector<ohlcv_bar> live_bars =
      run_candlestick_query(stock::NVDA, "1m", window_start, window_end);
  ASSERT_EQ(live_bars.size(), 1u);
  EXPECT_EQ(live_bars[0].time, current_minute);
  EXPECT_DOUBLE_EQ(live_bars[0].open, 100.0);
  EXPECT_DOUBLE_EQ(live_bars[0].high, 105.0);
  EXPECT_DOUBLE_EQ(live_bars[0].low, 98.0);
  EXPECT_DOUBLE_EQ(live_bars[0].close, 102.0);
  EXPECT_EQ(live_bars[0].volume, 50);

  // 2. Minute with only last = 0.0 ticks returns zero bars.
  save_market_tick(stock::AAPL, current_minute + seconds{12}, 0.0, 40);
  EXPECT_TRUE(run_candlestick_query(stock::AAPL, "1m", window_start, window_end)
                  .empty());

  // 3. Unfinalized current_minute - 1m rollover lag is also backfilled.
  save_market_tick(stock::AMD, prev_minute + seconds{10}, 50.0, 4);
  save_market_tick(stock::AMD, prev_minute + seconds{25}, 55.0, 6);
  std::vector<ohlcv_bar> lag_bars =
      run_candlestick_query(stock::AMD, "1m", window_start, window_end);
  ASSERT_EQ(lag_bars.size(), 1u);
  EXPECT_EQ(lag_bars[0].time, prev_minute);
  EXPECT_DOUBLE_EQ(lag_bars[0].open, 50.0);
  EXPECT_DOUBLE_EQ(lag_bars[0].high, 55.0);
  EXPECT_DOUBLE_EQ(lag_bars[0].low, 50.0);
  EXPECT_DOUBLE_EQ(lag_bars[0].close, 55.0);
  EXPECT_EQ(lag_bars[0].volume, 10);

  // 4. Multi-minute bucket merges finalized 1m candle + live current_minute.
  // Pick the smallest bucket step where current_minute > bucket_start so an
  // earlier minute in the same bucket exists.
  const std::vector<std::pair<std::string_view, minutes>> merge_steps = {
      {"5m", minutes{5}},
      {"20m", minutes{20}},
      {"1h", minutes{60}},
      {"1d", minutes{1440}},
  };
  for (const auto& [step_label, step_dur] : merge_steps) {
    const int64_t mins_since_epoch =
        duration_cast<minutes>(current_minute.time_since_epoch()).count();
    const int64_t rem = mins_since_epoch % step_dur.count();
    if (rem == 0) continue;

    const system_clock::time_point bucket_start = current_minute - minutes{rem};
    save_candle(stock::NVDA, bucket_start, 95.0, 103.0, 94.0, 99.0, 30);
    std::vector<ohlcv_bar> merged = run_candlestick_query(
        stock::NVDA, step_label, bucket_start, window_end);
    ASSERT_EQ(merged.size(), 1u) << step_label;
    EXPECT_EQ(merged[0].time, bucket_start);
    EXPECT_DOUBLE_EQ(merged[0].open, 95.0);
    EXPECT_DOUBLE_EQ(merged[0].high, 105.0);
    EXPECT_DOUBLE_EQ(merged[0].low, 94.0);
    EXPECT_DOUBLE_EQ(merged[0].close, 102.0);
    EXPECT_EQ(merged[0].volume, 80);
    break;
  }

  // 5. Finalized candle supersedes live ticks with zero duplicate bars.
  save_candle(stock::NVDA, current_minute, 200.0, 210.0, 195.0, 205.0, 999);
  std::vector<ohlcv_bar> finalized =
      run_candlestick_query(stock::NVDA, "1m", prev_minute, window_end);
  int current_minute_count = 0;
  for (const ohlcv_bar& bar : finalized) {
    if (bar.time == current_minute) {
      ++current_minute_count;
      EXPECT_DOUBLE_EQ(bar.open, 200.0);
      EXPECT_DOUBLE_EQ(bar.high, 210.0);
      EXPECT_DOUBLE_EQ(bar.low, 195.0);
      EXPECT_DOUBLE_EQ(bar.close, 205.0);
      EXPECT_EQ(bar.volume, 999);
    }
  }
  EXPECT_EQ(current_minute_count, 1);

  // 6. Inverted window returns 0 rows.
  EXPECT_TRUE(run_candlestick_query(stock::NVDA, "1m", window_end, window_start)
                  .empty());

  // 7. Historical window (< current_minute - 1m) does not backfill from market.
  save_market_tick(
      stock::TSLA, current_minute - minutes{10} + seconds{15}, 300.0, 25);
  EXPECT_TRUE(run_candlestick_query(
                  stock::TSLA,
                  "1m",
                  current_minute - minutes{15},
                  current_minute - minutes{5})
                  .empty());
}

TEST_F(CandlestickQueryTest, ExplainAnalyzeUsesIndexes) {
  wait_past_minute_rollover_guard();
  const system_clock::time_point current_minute = db_current_minute();

  // Seed multi-symbol, multi-page tables so planner naturally chooses indexes.
  pg::execute(
      *_conn,
      R"sql(
        INSERT INTO candles (
          symbol, open, close, high, low, volume, opened_at, duration_us
        )
        SELECT
          s.sym,
          100.0 + (g % 10),
          101.0 + (g % 10),
          102.0 + (g % 10),
          99.0 + (g % 10),
          1000,
          date_trunc('minute', NOW() AT TIME ZONE 'UTC')
            - (g || ' minutes')::INTERVAL,
          60000000
        FROM generate_series(1, 5000) AS g
        CROSS JOIN (VALUES (1), (2), (4), (16)) AS s(sym)
        ON CONFLICT DO NOTHING;
      )sql");

  pg::execute(
      *_conn,
      R"sql(
        INSERT INTO market (
          symbol, bid, bid_lots, ask, ask_lots, last, last_lots, emitted_at
        )
        SELECT
          s.sym,
          99.9,
          10,
          100.1,
          10,
          100.0 + (g % 5),
          25,
          date_trunc('minute', NOW() AT TIME ZONE 'UTC')
            - ((g * 5) || ' seconds')::INTERVAL
        FROM generate_series(1, 3000) AS g
        CROSS JOIN (VALUES (1), (2), (4), (16)) AS s(sym)
        ON CONFLICT DO NOTHING;
      )sql");

  // Ensure live current_minute also hits market without an existing candle.
  save_market_tick(stock::NVDA, current_minute + seconds{15}, 125.0, 42);
  pg::execute(*_conn, "VACUUM ANALYZE candles;");
  pg::execute(*_conn, "VACUUM ANALYZE market;");

  std::string sql = substitute_grafana_vars(
      _candlestick_sql,
      stock::NVDA,
      "auto",
      current_minute - hours{6},
      current_minute + seconds{59});

  for (bool disable_seqscan : {false, true}) {
    SCOPED_TRACE(disable_seqscan ? "enable_seqscan=off" : "default planner");
    Json::Value explain = run_explain_analyze(sql, disable_seqscan);
    ASSERT_TRUE(explain.isArray());
    ASSERT_EQ(explain.size(), 1u);

    std::vector<std::string> nodes;
    bool has_seq_scan = false;
    std::set<std::string> scanned_indexes;
    collect_plan_nodes(
        explain[0]["Plan"], nodes, has_seq_scan, scanned_indexes);

    EXPECT_FALSE(has_seq_scan)
        << "Unexpected Seq Scan in plan: " << to_string(explain);
    EXPECT_TRUE(scanned_indexes.contains("candles_pkey"));
    EXPECT_TRUE(scanned_indexes.contains("market_pkey"));
  }
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  howling::initialize_runfiles(argv[0]);
  testing::InitGoogleTest(&argc, argv);
  absl::ParseCommandLine(argc, argv);
  return RUN_ALL_TESTS();
}
