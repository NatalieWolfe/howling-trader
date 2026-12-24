#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <unordered_set>
#include <utility>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/str_cat.h"
#include "api/schwab.h"
#include "api/schwab/configuration.h"
#include "cli/printing.h"
#include "containers/vector.h"
#include "data/account.pb.h"
#include "data/candle.pb.h"
#include "data/load_analyzer.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "data/utilities.h"
#include "environment/configuration.h"
#include "environment/init.h"
#include "files/files.h"
#include "howling_tools/market_calendar.h"
#include "howling_tools/session_shutdown.h"
#include "services/database.h"
#include "services/db/register.h"
#include "services/db/schema/market_hours.h"
#include "services/market_watch.h"
#include "services/registry/registry.h"
#include "services/security/register.h"
#include "signaling/cancellation.h"
#include "strings/format.h"
#include "time/conversion.h"
#include "trading/executor.h"
#include "trading/trading_state.h"

ABSL_FLAG(
    std::vector<howling::stock::Symbol>,
    stocks,
    {},
    "Comma-separated list of stock symbols to evaluate against.");
ABSL_FLAG(std::string, analyzer, "howling", "Name of an analyzer to evaluate.");
ABSL_FLAG(std::string, account, "", "Name of account to use for trading.");

namespace howling {
namespace {

using namespace ::std::chrono_literals;

using ::std::chrono::floor;
using ::std::chrono::minutes;
using ::std::chrono::system_clock;

class execution_printer {
public:
  execution_printer() {}

  void print(
      const Candle& candle,
      const decision& d,
      const std::optional<trading_state::position>& trade) {
    _clear_line();
    if (_update_limits(candle)) {
      std::cout << "\nPrint bounds " << _params.candle_print_min << "-"
                << _params.candle_print_max << "\n\n";
    }
    if (d.act == action::BUY && trade) _params.last_buy_price = trade->price;
    std::cout << print_candle(d, trade, candle, _params) << "\n";
    _print_length = 0;
    _reset_current_minute();
  }

  void print(const Market& market) {
    if (market.last() == 0.0) return;

    if (_current_minute.open() == 0.0) {
      _current_minute.set_open(market.last());
      *_current_minute.mutable_opened_at() = to_proto(
          std::chrono::floor<std::chrono::minutes>(
              to_std_chrono(market.emitted_at())));
    }
    _current_minute.set_close(market.last());
    _current_minute.set_low(std::min(_current_minute.low(), market.last()));
    _current_minute.set_high(std::max(_current_minute.high(), market.last()));
    *_current_minute.mutable_duration() = to_proto(
        to_std_chrono(market.emitted_at()) -
        to_std_chrono(_current_minute.opened_at()));

    _clear_line();
    _update_limits(_current_minute);
    std::string line =
        print_candle(NO_ACTION, std::nullopt, _current_minute, _params);
    _print_length = 165; // line.length();
    std::cout << line << std::flush;
  }

private:
  void _clear_line() {
    if (_print_length > 0) {
      std::cout << '\r' << std::string(_print_length, ' ') << '\r';
    }
    _print_length = 0;
  }

  void _reset_current_minute() {
    _current_minute.Clear();
    _current_minute.set_low(std::numeric_limits<double>::max());
    _current_minute.set_high(std::numeric_limits<double>::min());
  }

  bool _update_limits(const Candle& candle) {
    _params.price_min = std::min(_params.price_min, candle.low());
    _params.price_max = std::max(_params.price_max, candle.high());
    if (candle.low() < _params.candle_print_min ||
        candle.high() > _params.candle_print_max) {
      _params.candle_print_min =
          std::min(_params.candle_print_min, candle.low() - 0.1);
      _params.candle_print_max =
          std::max(_params.candle_print_max, candle.high() + 0.1);
      return true;
    }
    return false;
  }

  print_candle_parameters _params{
      .price_min = std::numeric_limits<double>::max(),
      .price_max = std::numeric_limits<double>::min(),
      .candle_print_min = std::numeric_limits<double>::max(),
      .candle_print_max = std::numeric_limits<double>::min(),
      .candle_width = 0.70};
  Candle _current_minute;
  int _print_length = 0;
};

Account get_account(schwab::api_connection& api) {
  std::vector<Account> accounts = api.get_accounts();
  for (const Account& account : accounts) {
    if (account.name() == absl::GetFlag(FLAGS_account)) return account;
  }
  LOG(INFO) << "Available accounts:";
  for (const Account& account : accounts) {
    LOG(INFO) << " - " << account.name();
  }
  throw std::runtime_error(
      "No account found with name '" + absl::GetFlag(FLAGS_account) + "'");
}

void load_positions(
    schwab::api_connection& api,
    trading_state& state,
    std::string_view account_id) {
  for (const stock::Position& position :
       api.get_account_positions(account_id)) {
    state.positions[position.symbol()].push_back(
        {.symbol = position.symbol(),
         .price = position.price(),
         .quantity = position.quantity()});
  }
}

trading_state
load_trading_state(schwab::api_connection& api, vector<stock::Symbol> symbols) {
  // TODO: Use account.available_funds for initial trading state.
  Account account = get_account(api);
  trading_state state{
      .available_stocks = std::move(symbols),
      .account_id = account.account_id(),
      .initial_funds = 20'000,
      .available_funds = 20'000};
  if (absl::GetFlag(FLAGS_use_real_money)) {
    load_positions(api, state, account.account_id());
  }

  return state;
}

void finalize_summary_metrics(metrics& m, const trading_state& state) {
  m.available_funds = state.available_funds;
  m.assets_value = state.total_positions_value();
}

// Converts Schwab market hours into the database storage representation.
storage::market_hours
to_storage_market_hours(const schwab::market_hours& hours) {
  return {
      .market_date = hours.market_date,
      .market_opened_at = hours.market_opened_at,
      .market_closed_at = hours.market_closed_at,
      .pre_market_opened_at = hours.pre_market_opened_at,
      .after_hours_closed_at = hours.after_hours_closed_at,
  };
}

void run() {
  if (absl::GetFlag(FLAGS_analyzer).empty()) {
    throw std::runtime_error("Must specify an analyzer.");
  }
  vector<stock::Symbol> symbols = absl::GetFlag(FLAGS_stocks);
  if (symbols.empty()) {
    throw std::runtime_error("Must specify at least one stock in --stocks.");
  }
  if (absl::GetFlag(FLAGS_account).empty()) {
    throw std::runtime_error("Must specify an account.");
  }

  const cancellation cancel;
  if (cancel.is_cancelled()) {
    LOG(INFO) << "Cancellation requested before session start (signal "
              << cancel.received_signal() << "); exiting.";
    return;
  }

  security::register_security_client();
  register_database_client();
  schwab::fetch_schwab_secrets();

  const system_clock::time_point session_start = system_clock::now();
  const std::string market_date = current_market_date(session_start);
  schwab::api_connection api;
  const schwab::market_hours hours = api.get_equity_market_hours(market_date);
  database_pool& db_pool = registry::get_service<database_pool>();
  db_pool.acquire()->save_market_hours(to_storage_market_hours(hours)).get();

  const std::optional<system_clock::time_point> shutdown_deadline =
      resolve_shutdown_deadline(hours);
  if (!shutdown_deadline.has_value()) {
    LOG(INFO) << "Equity market is closed on " << hours.market_date
              << "; exiting.";
    return;
  }
  if (system_clock::now() >= *shutdown_deadline) {
    LOG(INFO) << "Current time is already past the session shutdown deadline ("
              << to_iso8601(*shutdown_deadline) << ") on " << hours.market_date
              << "; exiting.";
    return;
  }

  std::unordered_set<stock::Symbol> trading_stocks{
      symbols.begin(), symbols.end()};
  stock::Symbol followed_stock = symbols.front();

  std::optional<execution_printer> printer;
  if (!absl::GetFlag(FLAGS_headless)) printer.emplace();

  trading_state state = load_trading_state(api, std::move(symbols));
  metrics m{.name = "Summary", .initial_funds = state.initial_funds};
  executor e{state};

  if (cancel.is_cancelled() || system_clock::now() >= *shutdown_deadline) {
    LOG(INFO) << "Shutdown triggered before starting market watch (signal "
              << cancel.received_signal() << "); exiting.";
    finalize_summary_metrics(m, state);
    std::cout << "\n" << print_metrics(m) << std::endl;
    return;
  }

  const system_clock::time_point market_closed_at = *hours.market_closed_at;
  schwab::stream_options stream_options = schwab::default_stream_options();
  stream_options.should_exit_on_close = [market_closed_at]() {
    return system_clock::now() >= market_closed_at;
  };
  auto watcher = std::make_unique<market_watch>(std::move(stream_options));

  std::jthread candle_streamer([&]() {
    auto anal = load_analyzer(absl::GetFlag(FLAGS_analyzer));
    for (const auto& [symbol, candle] : watcher->candle_stream()) {
      if (!trading_stocks.contains(symbol)) continue;

      system_clock::duration candle_duration = to_std_chrono(candle.duration());
      if (candle_duration != 60s) {
        throw std::runtime_error("Unexpected candle duration received!");
      }
      const system_clock::time_point candle_end =
          to_std_chrono(candle.opened_at()) + candle_duration;
      state.time_now.store(candle_end);
      add_next_minute(state.market[symbol], candle);

      decision d = NO_ACTION;
      std::optional<trading_state::position> trade = std::nullopt;
      trading::Action trade_act = trading::ACTION_UNSPECIFIED;
      if (candle_end < market_closed_at) {
        d = anal->analyze(symbol, state);
        if (d.act == action::BUY) {
          trade = e.buy(symbol, m);
          trade_act = trading::BUY;
        } else if (d.act == action::SELL) {
          trade = e.sell(symbol, m);
          trade_act = trading::SELL;
        }
      }

      if (trade) {
        trading::TradeRecord record;
        record.set_symbol(symbol);
        *record.mutable_executed_at() = to_proto(system_clock::now());
        record.set_action(trade_act);
        record.set_price(trade->price);
        record.set_quantity(trade->quantity);
        record.set_confidence(d.confidence);
        record.set_dry_run(!absl::GetFlag(FLAGS_use_real_money));
        db_pool.acquire()->save_trade(record);
      }

      if (absl::GetFlag(FLAGS_headless)) {
        if (trade) {
          LOG(INFO) << "TRADE: " << stock::Symbol_Name(symbol) << " "
                    << (d.act == action::BUY ? " BUY" : "SELL") << " "
                    << trade->quantity << " @ " << trade->price << " ("
                    << d.confidence << ")";
        }
      } else if (printer && symbol == followed_stock) {
        printer->print(candle, d, trade);
      }
    }
  });

  std::jthread market_streamer([&]() {
    for (const Market& market : watcher->market_stream()) {
      if (!trading_stocks.contains(market.symbol())) continue;
      if (printer && market.symbol() == followed_stock) {
        printer->print(market);
      }
      e.update_market(std::move(market));
    }
  });

  std::jthread candle_saver([&]() {
    for (const auto& [symbol, candle] : watcher->candle_stream()) {
      db_pool.acquire()->save(symbol, candle).get();
    }
  });

  std::jthread market_saver([&]() {
    for (const Market& market : watcher->market_stream()) {
      db_pool.acquire()->save(market).get();
    }
  });

  cancellation session_cancel = cancellation::with_parent(cancel);
  std::atomic_bool stream_closed{false};
  std::jthread watcher_thread([&]() {
    vector<stock::Symbol> all_stocks;
    for (stock::Symbol symbol : list_stock_symbols()) {
      all_stocks.push_back(symbol);
    }
    watcher->start(all_stocks);
    stream_closed.store(true);
    session_cancel.cancel();
  });

  // Wait for the trading state to catch up with wall-clock time while honoring
  // the session shutdown deadline and cancellation signals.
  std::optional<shutdown_reason> reason = wait_for_catch_up(
      [&state]() { return state.time_now.load(); },
      *shutdown_deadline,
      session_cancel);
  if (!reason.has_value()) {
    // Wait until the wall-clock session shutdown deadline, cancellation, or
    // clean peer disconnect.
    reason = wait_for_shutdown(*shutdown_deadline, session_cancel);
  }

  if (cancel.is_cancelled()) {
    LOG(INFO) << "Shutting down due to cancellation request (signal "
              << cancel.received_signal() << ").";
  } else if (stream_closed.load()) {
    LOG(INFO) << "Schwab closed the stream after market close; shutting down.";
  } else {
    LOG(INFO) << "Reached session shutdown deadline; shutting down.";
  }

  watcher = nullptr;
  watcher_thread.join();
  market_saver.join();
  candle_saver.join();
  market_streamer.join();
  candle_streamer.join();

  finalize_summary_metrics(m, state);
  std::cout << "\n" << print_metrics(m) << std::endl;
}

} // namespace
} // namespace howling

int main(int argc, char** argv) {
  howling::init(argc, argv);

  try {
    howling::run();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
  } catch (...) { std::cerr << "!!!! UNKNOWN ERROR THROWN !!!!" << std::endl; }
  return 1;
}
