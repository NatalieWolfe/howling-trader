#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/strings/str_replace.h"
#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "data/trade.pb.h"
#include "environment/runfiles.h"
#include "files/files.h"
#include "google/protobuf/duration.pb.h"
#include "google/protobuf/timestamp.pb.h"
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

using ::std::chrono::duration_cast;
using ::std::chrono::hours;
using ::std::chrono::milliseconds;
using ::std::chrono::minutes;
using ::std::chrono::seconds;
using ::std::chrono::sys_days;
using ::std::chrono::system_clock;
using ::testing::Contains;
using ::testing::HasSubstr;
using ::testing::Pair;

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

struct trade_point {
  system_clock::time_point time;
  double price = 0.0;
};

struct trade_annotation {
  system_clock::time_point time;
  std::string text;
  std::string tags;
};

int64_t to_epoch_ms(system_clock::time_point point) {
  return duration_cast<milliseconds>(point.time_since_epoch()).count();
}

system_clock::time_point
utc_time(int year, unsigned month, unsigned day, int hour = 0, int minute = 0) {
  sys_days date{
      std::chrono::year{year} / std::chrono::month{month} /
      std::chrono::day{day}};
  return date + hours{hour} + minutes{minute};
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

    Json::Value dashboard =
        to_json(files::read_file(runfile(DASHBOARD_RUNFILE)));
    for (const Json::Value& item : dashboard["templating"]["list"]) {
      if (item["name"].asString() == "symbol") {
        _symbol_sql = item["query"].asString();
      }
    }
    _candlestick_sql =
        dashboard["panels"][0]["targets"][0]["rawSql"].asString();
    _buy_points_sql = dashboard["panels"][0]["targets"][1]["rawSql"].asString();
    _sell_points_sql =
        dashboard["panels"][0]["targets"][2]["rawSql"].asString();
    _buy_anno_sql =
        dashboard["annotations"]["list"][0]["target"]["rawSql"].asString();
    _sell_anno_sql =
        dashboard["annotations"]["list"][1]["target"]["rawSql"].asString();
    ASSERT_FALSE(_symbol_sql.empty());
    ASSERT_FALSE(_candlestick_sql.empty());
    ASSERT_FALSE(_buy_points_sql.empty());
    ASSERT_FALSE(_sell_points_sql.empty());
    ASSERT_FALSE(_buy_anno_sql.empty());
    ASSERT_FALSE(_sell_anno_sql.empty());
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
    tick.set_last(last);
    tick.set_last_lots(last_lots);
    *tick.mutable_emitted_at() = to_proto(emitted_at);
    _db->save(tick).get();
  }

  void save_trade(
      stock::Symbol symbol,
      system_clock::time_point executed_at,
      trading::Action action,
      double price,
      int64_t quantity,
      double confidence,
      bool dry_run) {
    trading::TradeRecord trade;
    trade.set_symbol(symbol);
    *trade.mutable_executed_at() = to_proto(executed_at);
    trade.set_action(action);
    trade.set_price(price);
    trade.set_quantity(quantity);
    trade.set_confidence(confidence);
    trade.set_dry_run(dry_run);
    _db->save_trade(trade).get();
  }

  std::string bind_vars(
      std::string_view raw_sql,
      stock::Symbol symbol,
      std::string_view bucket,
      std::string_view trade_mode,
      system_clock::time_point window_start,
      system_clock::time_point window_end) {
    return absl::StrReplaceAll(
        raw_sql,
        {
            {"${symbol}", std::to_string(static_cast<int>(symbol))},
            {"${bucket}", bucket},
            {"${trade_mode}", trade_mode},
            {"$__from", std::to_string(to_epoch_ms(window_start))},
            {"$__to", std::to_string(to_epoch_ms(window_end))},
        });
  }

  std::vector<ohlcv_bar> run_candlestick_query(
      stock::Symbol symbol,
      std::string_view bucket,
      system_clock::time_point window_start,
      system_clock::time_point window_end) {
    pg::query q{
        *_conn,
        bind_vars(
            _candlestick_sql,
            symbol,
            bucket,
            "live",
            window_start,
            window_end)};
    std::vector<ohlcv_bar> bars;
    while (q.step()) {
      ohlcv_bar bar;
      q.read_all(bar.time, bar.open, bar.high, bar.low, bar.close, bar.volume);
      bars.push_back(bar);
    }
    return bars;
  }

  std::vector<trade_point> run_trade_points(
      std::string_view raw_sql,
      stock::Symbol symbol,
      std::string_view bucket,
      std::string_view trade_mode,
      system_clock::time_point window_start,
      system_clock::time_point window_end) {
    pg::query q{
        *_conn,
        bind_vars(
            raw_sql, symbol, bucket, trade_mode, window_start, window_end)};
    std::vector<trade_point> points;
    while (q.step()) {
      trade_point pt;
      q.read_all(pt.time, pt.price);
      points.push_back(pt);
    }
    return points;
  }

  std::vector<trade_annotation> run_trade_annotations(
      std::string_view raw_sql,
      stock::Symbol symbol,
      std::string_view trade_mode,
      system_clock::time_point window_start,
      system_clock::time_point window_end) {
    pg::query q{
        *_conn,
        bind_vars(raw_sql, symbol, "1m", trade_mode, window_start, window_end)};
    std::vector<trade_annotation> annos;
    while (q.step()) {
      trade_annotation anno;
      q.read_all(anno.time, anno.text, anno.tags);
      annos.push_back(std::move(anno));
    }
    return annos;
  }

  mock_security_client _mock_security;
  std::unique_ptr<postgres_database> _db;
  pg::unique_conn _conn;
  std::string _symbol_sql;
  std::string _candlestick_sql;
  std::string _buy_points_sql;
  std::string _sell_points_sql;
  std::string _buy_anno_sql;
  std::string _sell_anno_sql;
};

TEST_F(CandlestickQueryTest, SymbolQueryReturnsActiveSymbols) {
  pg::query q{*_conn, _symbol_sql};
  std::map<int32_t, std::string> symbols;
  while (q.step()) {
    int32_t id = 0;
    std::string name;
    q.read_all(id, name);
    EXPECT_GT(id, 0);
    symbols.emplace(id, std::move(name));
  }

  EXPECT_THAT(
      symbols, Contains(Pair(static_cast<int32_t>(stock::NVDA), "NVDA")));
  EXPECT_THAT(
      symbols, Contains(Pair(static_cast<int32_t>(stock::AAPL), "AAPL")));
}

TEST_F(CandlestickQueryTest, ManualAndAutoBucketingAggregatesOhlcv) {
  const system_clock::time_point start = utc_time(2026, 1, 15, 14, 0);
  save_candle(stock::NVDA, start, 100, 104, 98, 102, 10);
  save_candle(stock::NVDA, start + minutes{1}, 102, 110, 101, 108, 20);
  save_candle(stock::NVDA, start + minutes{4}, 108, 109, 95, 99, 15);
  save_candle(stock::NVDA, start + minutes{7}, 99, 103, 97, 101, 12);

  // Manual 5m bucket aggregates OHLCV across constituent 1m candles.
  std::vector<ohlcv_bar> bars_5m =
      run_candlestick_query(stock::NVDA, "5m", start, start + minutes{10});
  ASSERT_EQ(bars_5m.size(), 2u);
  EXPECT_EQ(bars_5m[0].time, start);
  EXPECT_DOUBLE_EQ(bars_5m[0].open, 100.0);
  EXPECT_DOUBLE_EQ(bars_5m[0].high, 110.0);
  EXPECT_DOUBLE_EQ(bars_5m[0].low, 95.0);
  EXPECT_DOUBLE_EQ(bars_5m[0].close, 99.0);
  EXPECT_EQ(bars_5m[0].volume, 45);
  EXPECT_EQ(bars_5m[1].time, start + minutes{5});
  EXPECT_EQ(bars_5m[1].volume, 12);

  // Auto bucket picks 1m for <=4h windows and 20m for 24h windows.
  std::vector<ohlcv_bar> auto_short = run_candlestick_query(
      stock::NVDA, "auto", start - hours{1}, start + hours{1});
  EXPECT_EQ(auto_short.size(), 4u);

  std::vector<ohlcv_bar> auto_day = run_candlestick_query(
      stock::NVDA, "auto", start - hours{23}, start + hours{1});
  ASSERT_EQ(auto_day.size(), 1u);
  EXPECT_EQ(auto_day[0].time, start);
  EXPECT_EQ(auto_day[0].volume, 57);
}

TEST_F(CandlestickQueryTest, LiveMinuteBackfillsFromMarketWithoutDuplicates) {
  system_clock::time_point current_minute;
  pg::execute_read(
      *_conn,
      "SELECT date_trunc('minute', NOW() AT TIME ZONE 'UTC') AT TIME ZONE "
      "'UTC'",
      current_minute);
  const system_clock::time_point window_start = current_minute - hours{1};
  const system_clock::time_point window_end = current_minute + seconds{59};

  // Backfills live minute from market ticks while ignoring last = 0.0 ticks.
  save_market_tick(stock::NVDA, current_minute + seconds{5}, 0.0, 50);
  save_market_tick(stock::NVDA, current_minute + seconds{10}, 100.0, 10);
  save_market_tick(stock::NVDA, current_minute + seconds{20}, 105.0, 20);
  save_market_tick(stock::NVDA, current_minute + seconds{30}, 98.0, 15);

  std::vector<ohlcv_bar> live =
      run_candlestick_query(stock::NVDA, "1m", window_start, window_end);
  ASSERT_EQ(live.size(), 1u);
  EXPECT_EQ(live[0].time, current_minute);
  EXPECT_DOUBLE_EQ(live[0].open, 100.0);
  EXPECT_DOUBLE_EQ(live[0].high, 105.0);
  EXPECT_DOUBLE_EQ(live[0].low, 98.0);
  EXPECT_DOUBLE_EQ(live[0].close, 98.0);
  EXPECT_EQ(live[0].volume, 45);

  // Finalized candle supersedes market ticks with zero duplicate bars.
  save_candle(stock::NVDA, current_minute, 200.0, 210.0, 195.0, 205.0, 999);
  std::vector<ohlcv_bar> finalized =
      run_candlestick_query(stock::NVDA, "1m", window_start, window_end);
  ASSERT_EQ(finalized.size(), 1u);
  EXPECT_DOUBLE_EQ(finalized[0].open, 200.0);
  EXPECT_EQ(finalized[0].volume, 999);

  // Historical windows well before now do not backfill from market.
  save_market_tick(
      stock::TSLA, current_minute - minutes{10} + seconds{15}, 300.0, 25);
  EXPECT_TRUE(run_candlestick_query(
                  stock::TSLA,
                  "1m",
                  current_minute - minutes{15},
                  current_minute - minutes{5})
                  .empty());
}

TEST_F(CandlestickQueryTest, TradeMarkersAndAnnotationsFilterByActionAndMode) {
  const system_clock::time_point start = utc_time(2026, 1, 15, 14, 0);
  const system_clock::time_point end = start + minutes{10};

  save_trade(
      stock::NVDA, start + seconds{2}, trading::BUY, 100.0, 10, 0.85, false);
  save_trade(
      stock::NVDA,
      start + minutes{1} + seconds{3},
      trading::BUY,
      104.0,
      5,
      0.50,
      true);
  save_trade(
      stock::NVDA,
      start + minutes{2} + seconds{4},
      trading::SELL,
      106.5,
      10,
      0.92,
      false);
  save_trade(
      stock::NVDA,
      start + minutes{3} + seconds{1},
      trading::HOLD,
      105.0,
      0,
      0.20,
      false);

  // Live mode returns only non-dry-run BUY/SELL trades (excluding HOLD).
  std::vector<trade_point> live_buys =
      run_trade_points(_buy_points_sql, stock::NVDA, "1m", "live", start, end);
  ASSERT_EQ(live_buys.size(), 1u);
  EXPECT_EQ(live_buys[0].time, start);
  EXPECT_DOUBLE_EQ(live_buys[0].price, 100.0);

  std::vector<trade_point> live_sells =
      run_trade_points(_sell_points_sql, stock::NVDA, "1m", "live", start, end);
  ASSERT_EQ(live_sells.size(), 1u);
  EXPECT_EQ(live_sells[0].time, start + minutes{2});
  EXPECT_DOUBLE_EQ(live_sells[0].price, 106.5);

  // Dry-run mode isolates simulated trades; All mode combines them into 5m
  // VWAP.
  std::vector<trade_point> dry_buys = run_trade_points(
      _buy_points_sql, stock::NVDA, "1m", "dry_run", start, end);
  ASSERT_EQ(dry_buys.size(), 1u);
  EXPECT_DOUBLE_EQ(dry_buys[0].price, 104.0);

  std::vector<trade_point> all_buys_5m =
      run_trade_points(_buy_points_sql, stock::NVDA, "5m", "all", start, end);
  ASSERT_EQ(all_buys_5m.size(), 1u);
  EXPECT_EQ(all_buys_5m[0].time, start);
  EXPECT_NEAR(all_buys_5m[0].price, (100.0 * 10 + 104.0 * 5) / 15.0, 1e-6);

  // Annotations retain exact execution timestamps, price/qty/conf text, & tags.
  std::vector<trade_annotation> buy_annos =
      run_trade_annotations(_buy_anno_sql, stock::NVDA, "all", start, end);
  ASSERT_EQ(buy_annos.size(), 2u);
  EXPECT_EQ(buy_annos[0].time, start + seconds{2});
  EXPECT_THAT(buy_annos[0].text, HasSubstr("BUY 10 @ $100.00"));
  EXPECT_THAT(buy_annos[0].text, HasSubstr("85.0%"));
  EXPECT_EQ(buy_annos[0].tags, "buy,live");
  EXPECT_THAT(buy_annos[1].text, HasSubstr("[DRY RUN]"));
  EXPECT_EQ(buy_annos[1].tags, "buy,dry_run");

  std::vector<trade_annotation> sell_annos =
      run_trade_annotations(_sell_anno_sql, stock::NVDA, "live", start, end);
  ASSERT_EQ(sell_annos.size(), 1u);
  EXPECT_EQ(sell_annos[0].time, start + minutes{2} + seconds{4});
  EXPECT_THAT(sell_annos[0].text, HasSubstr("SELL 10 @ $106.50"));
  EXPECT_EQ(sell_annos[0].tags, "sell,live");
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  testing::InitGoogleTest(&argc, argv);
  absl::ParseCommandLine(argc, argv);
  return RUN_ALL_TESTS();
}
