#include "api/schwab.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <ranges>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "api/schwab/connect.h"
#include "api/schwab/utils.h"
#include "boost/asio.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"
#include "boost/url.hpp"
#include "containers/vector.h"
#include "data/account.pb.h"
#include "data/candle.pb.h"
#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "functional/retry.h"
#include "google/protobuf/util/time_util.h"
#include "net/connect.h"
#include "net/url.h"
#include "services/authenticate.h"
#include "strings/json.h"
#include "strings/parse.h"
#include "time/conversion.h"
#include "json/json.h"

ABSL_FLAG(
    absl::Duration,
    schwab_auth_timeout,
    absl::Minutes(10),
    "The maximum amount of time to wait for Schwab authentication to "
    "complete.");

ABSL_FLAG(
    absl::Duration,
    schwab_stream_read_timeout,
    absl::Seconds(35),
    "The maximum amount of time to wait for a message or heartbeat on the "
    "Schwab WebSocket stream before reconnecting.");

namespace howling::schwab {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace urls = ::boost::urls;

using ::google::protobuf::util::TimeUtil;

using http_headers = beast::http::field;
using http_response =
    ::boost::beast::http::response<::boost::beast::http::dynamic_body>;
using http_request =
    ::boost::beast::http::request<::boost::beast::http::string_body>;

enum class stream_code : int { SUCCESS = 0 };

bool operator==(const Json::Value& json, stream_code code) {
  return json.isInt() && json == static_cast<int>(code);
}

void check_json(
    bool passed, std::source_location loc = std::source_location::current()) {
  if (!passed) {
    throw std::runtime_error(
        absl::StrCat(
            "[",
            loc.file_name(),
            ":",
            loc.line(),
            "] Invalid JSON schema received."));
  }
}

std::string to_string(const Json::Value& root) {
  static const Json::StreamWriterBuilder builder = ([]() {
    Json::StreamWriterBuilder builder;
    builder["commentStyle"] = "None";
    builder["indentation"] = "";
    return builder;
  })();
  return Json::writeString(builder, root);
}

http_request make_request(
    beast::http::verb verb,
    const net::url& url,
    std::string_view bearer_token) {
  beast::http::request<beast::http::string_body> req{
      verb,
      url.target,
      /*http_version=*/11};
  // TODO: Set custom user agent.
  req.set(http_headers::host, url.host);
  req.set(http_headers::accept, "application/json");
  req.set(http_headers::accept_encoding, "gzip, deflate");
  req.set(http_headers::authorization, absl::StrCat("Bearer ", bearer_token));
  return req;
}

http_response send_request(
    const std::unique_ptr<net::connection>& conn, const http_request& req) {
  beast::http::write(conn->stream(), req);
  beast::flat_buffer buffer;
  http_response res;
  beast::http::read(conn->stream(), buffer, res);

  LOG(INFO) << res.result_int() << " " << res.reason() << " : response("
            << res.body().size() << " bytes)";

  if (res.result_int() != 200) {
    LOG(ERROR) << get_response_body(res);
    throw std::runtime_error(
        absl::StrCat(
            "Bad response from Schwab API server: ",
            res.result_int(),
            " ",
            std::string_view{res.reason()}));
  }
  return res;
}

Json::Value send_request(
    const std::unique_ptr<net::connection>& conn,
    std::string_view bearer_token,
    const net::url& url) {
  LOG(INFO) << "GET " << url.target;

  beast::http::request<beast::http::string_body> req =
      make_request(beast::http::verb::get, url, bearer_token);
  http_response res = send_request(conn, req);
  return to_json(get_response_body(res));
}

Json::Value send_request(
    const std::unique_ptr<net::connection>& conn,
    std::string_view bearer_token,
    const net::url& url,
    const Json::Value& body) {
  LOG(INFO) << "POST " << url.target;

  beast::http::request<beast::http::string_body> req =
      make_request(beast::http::verb::post, url, bearer_token);
  std::string body_str = to_string(body);
  req.set(http_headers::content_length, std::to_string(body_str.size()));
  req.set(http_headers::content_type, "application/json");
  req.body() = std::move(body_str);
  http_response res = send_request(conn, req);
  return to_json(get_response_body(res));
}

std::string format_time(const std::chrono::system_clock::time_point& time) {
  using namespace ::std::chrono;
  return std::to_string(
      duration_cast<milliseconds>(time.time_since_epoch()).count());
}

net::url make_url(
    stock::Symbol symbol,
    const api_connection::get_history_parameters& params) {
  urls::url url;
  url.set_scheme("https");
  url.set_host(get_schwab_host());
  url.set_path("/marketdata/v1/pricehistory");
  url.params().append({"symbol", stock::Symbol_Name(symbol)});
  url.params().append({"periodType", params.period_type});
  url.params().append({"period", std::to_string(params.period)});
  url.params().append({"frequencyType", params.frequency_type});
  url.params().append({"frequency", std::to_string(params.frequency)});

  if (params.start_date) {
    url.params().append({"startDate", format_time(*params.start_date)});
  }
  if (params.end_date) {
    url.params().append({"endDate", format_time(*params.end_date)});
  }
  if (params.need_extended_hours_data) {
    url.params().append({"needExtendedHoursData", "true"});
  }
  if (params.need_previous_close) {
    url.params().append({"needPreviousClose", "true"});
  }

  return {
      .service = url.scheme(),
      .host = url.host(),
      .target = absl::StrCat(url.path(), "?", url.query())};
}

Json::Value get_streamer_info(const cancellation& cancel) {
  net::url user_pref_url = make_net_url("/trader/v1/userPreference");
  std::unique_ptr<net::connection> api_conn =
      net::make_connection(user_pref_url);
  std::string bearer_token = token_manager::get_instance().get_bearer_token(
      /*clear_cache=*/false, /*timeout=*/std::chrono::minutes(5), cancel);
  Json::Value root = send_request(api_conn, bearer_token, user_pref_url);
  Json::Value streamer_info = Json::nullValue;

  check_json(root.isObject());
  const Json::Value* streamer = root.find("streamerInfo");
  check_json(streamer && streamer->isArray());
  streamer_info = streamer->front();
  check_json(streamer_info.isObject());

  return streamer_info;
}

streamer_session_info fetch_default_session_info(const cancellation& cancel) {
  Json::Value streamer_info = get_streamer_info(cancel);
  urls::url stream_url{streamer_info["streamerSocketUrl"].asString()};
  return streamer_session_info{
      .socket_url =
          {.service = "443",
           .host = stream_url.host(),
           .target = std::string{stream_url.encoded_target()}},
      .customer_id = streamer_info["schwabClientCustomerId"].asString(),
      .correlation_id = streamer_info["schwabClientCorrelId"].asString(),
      .channel = streamer_info["schwabClientChannel"].asString(),
      .function_id = streamer_info["schwabClientFunctionId"].asString(),
      .bearer_token = token_manager::get_instance().get_bearer_token(
          /*clear_cache=*/false, /*timeout=*/std::chrono::minutes(5), cancel),
  };
}

Json::Value make_order(
    std::string_view instruction,
    const api_connection::order_parameters& params) {
  Json::Value body = Json::objectValue;
  body["session"] = std::string{params.session};
  body["duration"] = std::string{params.duration};
  body["orderType"] = std::string{params.order_type};
  body["orderStrategyType"] = std::string{params.order_strategy};
  body["complexOrderStrategyType"] = std::string{params.complexity_strategy};
  body["price"] = params.price;

  Json::Value order = Json::objectValue;
  order["instruction"] = std::string{instruction};
  order["quantity"] = params.quantity;
  Json::Value& instrument = order["instrument"] = Json::objectValue;
  instrument["symbol"] = stock::Symbol_Name(params.symbol);
  instrument["assetType"] = "EQUITY";

  Json::Value& order_collection = body["orderLegCollection"] = Json::arrayValue;
  order_collection.append(std::move(order));

  return body;
}

// Parses a Schwab `/marketdata/v1/markets/equity` JSON payload into
// `market_hours`.
market_hours parse_equity_market_hours_json(
    const Json::Value& root, std::string_view market_date) {
  check_json(root.isObject());
  const Json::Value* equity = root.find("equity");
  check_json(equity && equity->isObject() && !equity->empty());

  const Json::Value* entry = equity->find("EQ");
  if (entry == nullptr) entry = equity->find("equity");
  if (entry == nullptr) entry = &(*equity->begin());
  check_json(entry != nullptr && entry->isObject());

  const Json::Value* is_open = entry->find("isOpen");
  check_json(is_open && is_open->isBool());

  market_hours hours{
      .market_date = std::string{market_date},
  };
  if (!is_open->asBool()) return hours;

  const Json::Value* session_hours = entry->find("sessionHours");
  check_json(session_hours && session_hours->isObject());

  const Json::Value* regular_market = session_hours->find("regularMarket");
  check_json(
      regular_market && regular_market->isArray() && !regular_market->empty());
  const Json::Value& regular = (*regular_market)[0];
  check_json(regular.isObject());

  const Json::Value* regular_start = regular.find("start");
  const Json::Value* regular_end = regular.find("end");
  check_json(regular_start && regular_start->isString());
  check_json(regular_end && regular_end->isString());
  hours.market_opened_at = parse_iso8601(regular_start->asString());
  hours.market_closed_at = parse_iso8601(regular_end->asString());

  if (const Json::Value* pre_market = session_hours->find("preMarket");
      pre_market != nullptr && !pre_market->isNull()) {
    check_json(pre_market->isArray());
    if (!pre_market->empty()) {
      const Json::Value& pre = (*pre_market)[0];
      check_json(pre.isObject());
      const Json::Value* pre_start = pre.find("start");
      check_json(pre_start && pre_start->isString());
      hours.pre_market_opened_at = parse_iso8601(pre_start->asString());
    }
  }

  if (const Json::Value* post_market = session_hours->find("postMarket");
      post_market != nullptr && !post_market->isNull()) {
    check_json(post_market->isArray());
    if (!post_market->empty()) {
      const Json::Value& post = (*post_market)[post_market->size() - 1];
      check_json(post.isObject());
      const Json::Value* post_end = post.find("end");
      check_json(post_end && post_end->isString());
      hours.after_hours_closed_at = parse_iso8601(post_end->asString());
    }
  }

  return hours;
}

} // namespace

api_connection::api_connection()
    : _conn{net::make_connection(make_net_url("/"))} {}

api_connection::api_connection(std::unique_ptr<net::connection> conn)
    : _conn{std::move(conn)} {
  if (!_conn) throw std::invalid_argument("Connection must not be null.");
}

// MARK: get_history

vector<Candle> api_connection::get_history(
    stock::Symbol symbol, const get_history_parameters& params) {
  std::vector<Candle> candles;
  net::url url = make_url(symbol, params);
  std::string bearer_token = token_manager::get_instance().get_bearer_token();

  Json::Value root = send_request(_conn, bearer_token, url);
  for (const Json::Value& val : root["candles"]) {
    Candle& candle = candles.emplace_back();
    candle.set_open(val["open"].asDouble());
    candle.set_close(val["close"].asDouble());
    candle.set_high(val["high"].asDouble());
    candle.set_low(val["low"].asDouble());
    candle.set_volume(val["volume"].asInt64());
    // TODO: Include and use correct proto time util methods.
    *candle.mutable_opened_at() =
        TimeUtil::MillisecondsToTimestamp(val["datetime"].asInt64());
    *candle.mutable_duration() = TimeUtil::SecondsToDuration(60);
  }

  return candles;
}

// MARK: get_accounts

std::vector<Account> api_connection::get_accounts() {
  net::url url = make_net_url("/trader/v1/accounts/accountNumbers");
  std::string bearer_token = token_manager::get_instance().get_bearer_token(
      false,
      std::chrono::duration_cast<std::chrono::milliseconds>(
          to_std_chrono(absl::GetFlag(FLAGS_schwab_auth_timeout))));

  Json::Value root = send_request(_conn, bearer_token, url);
  check_json(root.isArray());

  std::unordered_map<std::string, Account*> accounts_by_number;
  std::vector<Account> accounts;
  accounts.reserve(root.size());
  for (const Json::Value& a : root) {
    check_json(a.isObject());
    const Json::Value* account_number = a.find("accountNumber");
    const Json::Value* hash = a.find("hashValue");
    check_json(account_number && account_number->isString());
    check_json(hash && hash->isString());

    Account& account = accounts.emplace_back();
    std::string number_str = account_number->asString();
    account.set_name(number_str.substr(number_str.size() - 3, 3));
    account.set_account_id(hash->asString());
    accounts_by_number[number_str] = &account;
  }

  url.target = "/trader/v1/accounts";
  root = send_request(_conn, bearer_token, url);
  check_json(root.isArray() && root.size() == accounts.size());
  for (const Json::Value& a : root) {
    check_json(a.isObject());
    const Json::Value* json_account = a.find("securitiesAccount");
    check_json(json_account && json_account->isObject());
    const Json::Value* account_number = json_account->find("accountNumber");
    const Json::Value* balance = json_account->find("currentBalances");
    check_json(account_number && account_number->isString());
    check_json(balance && balance->isObject());
    const Json::Value* cash = balance->find("cashAvailableForTrading");
    check_json(cash && cash->isDouble());

    auto acct_itr = accounts_by_number.find(account_number->asString());
    if (acct_itr == accounts_by_number.end()) {
      throw std::runtime_error(
          absl::StrCat(
              "Unknown account details pulled: ",
              account_number->asString().substr(
                  account_number->asString().size() - 3)));
    }
    acct_itr->second->set_available_funds(cash->asDouble());
  }

  return accounts;
}

// MARK: get_account_positions

std::vector<stock::Position>
api_connection::get_account_positions(std::string_view account_id) {
  net::url url = make_net_url(
      absl::StrCat("/trader/v1/accounts/", account_id, "?fields=positions"));
  std::string bearer_token = token_manager::get_instance().get_bearer_token();

  Json::Value root = send_request(_conn, bearer_token, url);
  check_json(root.isObject());
  const Json::Value* securities = root.find("securitiesAccount");
  check_json(securities && securities->isObject());
  const Json::Value* positions_json = securities->find("positions");
  check_json(positions_json && positions_json->isArray());

  std::vector<stock::Position> positions;
  for (const Json::Value& json_position : *positions_json) {
    const Json::Value* instrument = json_position.find("instrument");
    check_json(instrument && instrument->isObject());
    const Json::Value* json_symbol = instrument->find("symbol");
    check_json(json_symbol && json_symbol->isString());

    // Skip any stocks which the trader does not support.
    stock::Symbol symbol;
    if (!stock::Symbol_Parse(json_symbol->asString(), &symbol)) continue;

    const Json::Value* price = json_position.find("averagePrice");
    const Json::Value* quantity = json_position.find("settledLongQuantity");
    check_json(price && price->isDouble());
    check_json(quantity && quantity->isDouble());

    stock::Position& position = positions.emplace_back();
    position.set_symbol(symbol);
    position.set_price(price->asDouble());
    position.set_quantity(static_cast<int64_t>(quantity->asDouble()));
  }

  return positions;
}

// MARK: get_equity_market_hours

market_hours
api_connection::get_equity_market_hours(std::string_view market_date) {
  if (market_date.empty()) {
    throw std::invalid_argument("market_date must not be empty.");
  }

  urls::url url;
  url.set_path("/marketdata/v1/markets/equity");
  url.params().append({"date", market_date});
  net::url target_url = make_net_url(std::string{url.encoded_target()});
  std::string bearer_token = token_manager::get_instance().get_bearer_token();

  Json::Value root = send_request(_conn, bearer_token, target_url);
  return parse_equity_market_hours_json(root, market_date);
}

void api_connection::place_buy(const order_parameters& params) {
  net::url url = make_net_url(
      absl::StrCat("/trader/v1/accounts/", params.account_id, "/orders"));
  Json::Value body = make_order("BUY", params);

  LOG(INFO) << to_string(body);
  LOG(WARNING) << "THIS IS NOT YET TESTED OR VERIFIED!";
  return;

  Json::Value res = send_request(
      _conn, token_manager::get_instance().get_bearer_token(), url, body);
}

void api_connection::place_sell(const order_parameters& params) {
  net::url url = make_net_url(
      absl::StrCat("/trader/v1/accounts/", params.account_id, "/orders"));
  Json::Value body = make_order("SELL", params);

  LOG(INFO) << to_string(body);
  LOG(WARNING) << "THIS IS NOT YET TESTED OR VERIFIED!";
  return;

  Json::Value res = send_request(
      _conn, token_manager::get_instance().get_bearer_token(), url, body);
}

// MARK: stream

stream_options default_stream_options() {
  stream_options options;
  options.websocket_options.read_timeout =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          to_std_chrono(absl::GetFlag(FLAGS_schwab_stream_read_timeout)));
  return options;
}

stream::stream() : stream(default_stream_options()) {}

stream::stream(stream_options options) : _options{std::move(options)} {
  _options.websocket_options.parent_cancellation = _cancellation;
  _options.reconnect_backoff.cancel = _cancellation;
  _data_cb = [](const Json::Value&) {
    LOG(WARNING) << "Dropping data packet. No chart callback registered.";
  };
  _market_cb = [](const Json::Value&) {
    LOG(WARNING) << "Dropping data packet. No market callback registered.";
  };
}

stream::~stream() {
  stop();
}

bool stream::_is_stopping() const {
  if (_cancellation.is_cancelled()) return true;
  std::lock_guard lock{_state_mutex};
  return _stopping;
}

void stream::start(std::function<void()> callback) {
  {
    std::lock_guard lock{_state_mutex};
    if (_stopping || _cancellation.is_cancelled()) {
      LOG(ERROR) << "Cannot start Schwab stream while it is stopping.";
      throw std::runtime_error(
          "Cannot start Schwab stream while it is stopping.");
    }
    _in_start = true;
    _start_thread_id = std::this_thread::get_id();
  }

  // Always clear active state and notify stop() waiters when start() exits.
  struct start_guard {
    stream& owner;
    ~start_guard() {
      std::lock_guard lock{owner._state_mutex};
      owner._conn.reset();
      owner._running = false;
      owner._in_start = false;
      owner._stopped_cv.notify_all();
    }
  } guard{*this};

  bool initial_callback_invoked = false;
  bool peer_closed = false;
  int reconnect_attempt = 0;
  while (!_is_stopping() && !peer_closed) {
    if (!_connect_with_backoff(
            callback,
            initial_callback_invoked,
            reconnect_attempt,
            peer_closed)) {
      break;
    }
    _run_message_loop(reconnect_attempt, peer_closed);
    _cleanup_connection();
  }
}

bool stream::_connect_with_backoff(
    const std::function<void()>& callback,
    bool& initial_callback_invoked,
    int& reconnect_attempt,
    bool& peer_closed) {
  try {
    backoff(_options.reconnect_backoff, [&]() {
      _establish_connection(
          callback, initial_callback_invoked, reconnect_attempt, peer_closed);
    });
    return !_is_stopping() && !peer_closed;
  } catch (const retry_cancelled_error&) {
    LOG(INFO) << "Schwab stream stopped cleanly.";
    return false;
  } catch (const retry_exceeded_error& err) {
    LOG(ERROR) << "Schwab stream reconnect backoff exceeded: " << err.what();
    return false;
  }
}

void stream::_establish_connection(
    const std::function<void()>& callback,
    bool& initial_callback_invoked,
    int& reconnect_attempt,
    bool& peer_closed) {
  _received_healthy_traffic = false;
  _subscribed_on_current_conn.clear();
  try {
    if (reconnect_attempt > 0) {
      LOG(INFO) << "Reconnecting to Schwab stream (attempt "
                << reconnect_attempt << ")...";
    }
    _login();
    if (_is_stopping()) return;

    // TODO: Attach to account order change notices here.

    std::vector<stock::Symbol> symbols;
    {
      std::lock_guard lock{_state_mutex};
      symbols = _subscribed_symbols;
    }
    _subscribe_to_symbols(symbols);
    _subscribed_on_current_conn.insert(symbols.begin(), symbols.end());

    _running = true;
    if (!initial_callback_invoked) {
      if (callback) callback();
      initial_callback_invoked = true;
    }
    if (reconnect_attempt > 0) {
      LOG(INFO) << "Reconnected to Schwab stream and re-subscribed "
                << _subscribed_on_current_conn.size() << " symbol(s).";
    }
    _received_healthy_traffic = false;
    if (!_is_stopping()) {
      _process_message();
      _received_healthy_traffic = true;
      reconnect_attempt = 0;
    }
  } catch (const std::exception& err) {
    if (_is_terminal_close(err)) {
      LOG(INFO) << "Schwab stream closed cleanly by peer; stopping without "
                << "reconnecting.";
      peer_closed = true;
      _cleanup_connection();
      return;
    }
    _handle_stream_error(err);
    _cleanup_connection();
    if (_is_stopping()) return;
    ++reconnect_attempt;
    throw retriable_error(err.what());
  }
}

void stream::_run_message_loop(int& reconnect_attempt, bool& peer_closed) {
  try {
    while (!_is_stopping()) {
      _process_message();
      _received_healthy_traffic = true;
      reconnect_attempt = 0;
    }
  } catch (const std::exception& err) {
    if (_is_terminal_close(err)) {
      LOG(INFO) << "Schwab stream closed cleanly by peer; stopping without "
                << "reconnecting.";
      peer_closed = true;
      return;
    }
    _handle_stream_error(err);
  }
  if (!_is_stopping()) ++reconnect_attempt;
}

void stream::_cleanup_connection() {
  std::shared_ptr<net::websocket> old_conn;
  {
    std::lock_guard lock{_state_mutex};
    old_conn = std::move(_conn);
  }
  _command_cbs.clear();
  _running = false;

  try {
    if (old_conn) old_conn->close();
  } catch (const std::exception& err) {
    LOG(WARNING) << "Ignoring error while closing Schwab stream connection: "
                 << err.what();
  } catch (...) {
    LOG(WARNING) << "Ignoring unknown error while closing Schwab stream "
                    "connection.";
  }
}

void stream::_handle_stream_error(const std::exception& err) {
  if (_is_stopping()) {
    LOG(INFO) << "Schwab stream stopped cleanly.";
    return;
  }
  if (const auto* sys_err =
          dynamic_cast<const boost::system::system_error*>(&err)) {
    if (sys_err->code() == beast::error::timeout) {
      LOG(WARNING) << "Schwab stream read timed out without receiving data "
                   << "or a heartbeat; scheduling reconnect.";
      return;
    }
    LOG(ERROR) << "Schwab stream connection error: [" << sys_err->code() << "] "
               << sys_err->what() << "; scheduling reconnect.";
    return;
  }
  LOG(ERROR) << "Schwab stream error: " << err.what()
             << "; scheduling reconnect.";
}

// Returns true when the peer closed the WebSocket cleanly and the caller's
// predicate instructs the stream to exit instead of reconnecting.
bool stream::_is_terminal_close(const std::exception& err) const {
  if (_is_stopping() || !_options.should_exit_on_close) return false;
  const auto* sys_err = dynamic_cast<const boost::system::system_error*>(&err);
  return sys_err != nullptr &&
      sys_err->code() == beast::websocket::error::closed &&
      _options.should_exit_on_close();
}

void stream::stop() {
  {
    std::lock_guard lock{_state_mutex};
    _stopping = true;
  }
  // _cancellation is configured as parent_cancellation on the active
  // WebSocket, so cancelling it propagates immediately to abort any in-flight
  // socket I/O on the start() thread.
  _cancellation.cancel();

  std::unique_lock lock{_state_mutex};
  if (_in_start && std::this_thread::get_id() != _start_thread_id) {
    _stopped_cv.wait(lock, [this]() { return !_in_start; });
  }
}

// MARK: stream data

void stream::add_symbol(stock::Symbol symbol) {
  bool should_subscribe_now = false;
  {
    std::lock_guard lock{_state_mutex};
    if (std::ranges::find(_subscribed_symbols, symbol) ==
        _subscribed_symbols.end()) {
      _subscribed_symbols.push_back(symbol);
    }
    should_subscribe_now = _in_start &&
        std::this_thread::get_id() == _start_thread_id && _conn != nullptr;
  }

  if (should_subscribe_now && !_subscribed_on_current_conn.contains(symbol)) {
    _subscribe_to_symbols(std::span{&symbol, 1});
    _subscribed_on_current_conn.insert(symbol);
  }
}

void stream::_subscribe_to_symbols(std::span<const stock::Symbol> symbols) {
  if (symbols.empty()) return;

  std::string keys = symbols |
      std::views::transform([](stock::Symbol symbol) -> const std::string& {
                       return stock::Symbol_Name(symbol);
                     }) |
      std::views::join_with(',') | std::ranges::to<std::string>();

  Json::Value parameters{Json::objectValue};
  parameters["keys"] = keys;
  auto callback = [keys](const Json::Value& response) {
    const Json::Value* content = response.find("content");
    check_json(content && content->isObject());
    const Json::Value* code = content->find("code");
    check_json(code && code->isInt());
    if (*code != stream_code::SUCCESS) {
      const Json::Value* service = response.find("service");
      const Json::Value* msg = content->find("msg");
      throw std::runtime_error(
          std::format(
              "Failed to add {} to {} stream: [{}] {}",
              keys,
              service ? service->asString() : "<unknown service>",
              code->asInt(),
              msg ? msg->asString() : "unknown"));
    }
  };

  // Chart fields:
  //
  // Field   | Name     | Type   | Description
  // --------|----------|--------|------------------------------------
  // 0 (key) | Symbol   | String | Ticker symbol in upper case
  // 1 (seq) | Sequence | long   | Identifies the candle minute
  // 2       | Open     | double | Opening price for the minute
  // 3       | High     | double | Highest price for the minute
  // 4       | Low      | double | Chart's lowest price for the minute
  // 5       | Close    | double | Closing price for the minute
  // 6       | Volume   | double | Total volume for the minute
  // 7       | Time     | long   | Milliseconds since Epoch
  parameters["fields"] = "0,1,2,3,4,5,6,7";
  _send_command(
      {.service = "CHART_EQUITY", .command = "ADD", .parameters = parameters},
      callback);

  // Levelone fields:
  //
  // Field | Name   | Type   | Description
  // 0     | Symbol | String | Ticker symbol in upper case
  // 1     | Bid $  | double | Current Bid Price
  // 2     | Ask $  | double | Current Ask Price
  // 3     | Last $ | double | Price at which the last trade was matched
  // 4     | Bid #  | int    | Number of shares for bid
  // 5     | Ask #  | int    | Number of shares for ask
  // 9     | Last # | long   | Number of shares traded with last trade
  parameters["fields"] = "0,1,2,3,4,5,9";
  _send_command(
      {.service = "LEVELONE_EQUITIES",
       .command = "ADD",
       .parameters = std::move(parameters)},
      std::move(callback));
}

void stream::on_chart(chart_callback_type cb) {
  _data_cb = [cb = std::move(cb)](const Json::Value& data) {
    const Json::Value* content = data.find("content");
    check_json(content && content->isArray());
    for (const Json::Value& json_candle : *content) {
      Candle candle;
      // See _subscribe_to_symbols for key reference table.
      candle.set_open(json_candle.find("2")->asDouble());
      candle.set_close(json_candle.find("5")->asDouble());
      candle.set_high(json_candle.find("3")->asDouble());
      candle.set_low(json_candle.find("4")->asDouble());
      candle.set_volume(
          static_cast<int64_t>(json_candle.find("6")->asDouble()));

      using namespace ::std::chrono;
      system_clock::time_point time{
          milliseconds{json_candle.find("7")->asInt64()}};
      system_clock::time_point opened_at = floor<minutes>(time);
      auto duration = time - opened_at;

      *candle.mutable_opened_at() = to_proto(opened_at);
      *candle.mutable_duration() =
          to_proto(duration == milliseconds(0) ? seconds(60) : duration);

      stock::Symbol symbol;
      if (!stock::Symbol_Parse(json_candle.find("key")->asString(), &symbol)) {
        throw std::runtime_error(
            absl::StrCat(
                "Unknown stock symbol returned: ",
                json_candle.find("key")->asString()));
      }

      cb(symbol, std::move(candle));
    }
  };
}

void stream::on_market(market_callback_type cb) {
  _market_cb = [cb = std::move(cb)](const Json::Value& data) {
    const Json::Value* content = data.find("content");
    const Json::Value* timestamp = data.find("timestamp");
    check_json(content && content->isArray());
    check_json(timestamp && timestamp->isInt64());
    auto time = to_proto(
        std::chrono::system_clock::time_point{
            std::chrono::milliseconds{timestamp->asInt64()}});

    for (const Json::Value& json_market : *content) {
      check_json(json_market.isObject());
      const Json::Value* key = json_market.find("key");
      check_json(key && key->isString());

      stock::Symbol symbol;
      if (!stock::Symbol_Parse(key->asString(), &symbol)) {
        throw std::runtime_error(
            absl::StrCat("Unknown stock symbol returned: ", key->asString()));
      }

      Market market;
      market.set_symbol(symbol);
      *market.mutable_emitted_at() = time;

      auto is_numeric = [](const Json::Value* val) {
        return val && val->isNumeric() && !val->isBool();
      };
      auto to_int64 = [](const Json::Value& val) {
        return val.isIntegral() ? val.asInt64()
                                : static_cast<int64_t>(val.asDouble());
      };

      // See _subscribe_to_symbols for key reference table.
      if (const Json::Value* val = json_market.find("1"); is_numeric(val)) {
        market.set_bid(val->asDouble());
      }
      if (const Json::Value* val = json_market.find("4"); is_numeric(val)) {
        market.set_bid_lots(to_int64(*val));
      }
      if (const Json::Value* val = json_market.find("2"); is_numeric(val)) {
        market.set_ask(val->asDouble());
      }
      if (const Json::Value* val = json_market.find("5"); is_numeric(val)) {
        market.set_ask_lots(to_int64(*val));
      }
      if (const Json::Value* val = json_market.find("3"); is_numeric(val)) {
        market.set_last(val->asDouble());
      }
      if (const Json::Value* val = json_market.find("9"); is_numeric(val)) {
        market.set_last_lots(to_int64(*val));
      }

      cb(symbol, std::move(market));
    }
  };
}

// MARK: stream commands

Json::Value stream::_make_command(command_parameters command) {
  Json::Value root{Json::objectValue};
  root["requestid"] = std::to_string(_request_counter++);
  root["service"] = std::string{command.service};
  root["command"] = std::string{command.command};
  root["SchwabClientCustomerId"] = _customer_id;
  root["SchwabClientCorrelId"] = _correlation_id;
  root["parameters"] = std::move(command.parameters);
  return root;
}

void stream::_send_command(
    command_parameters command, command_callback_type cb) {
  if (cb) { _command_cbs[_request_counter] = std::move(cb); }
  std::string command_string = to_string(_make_command(std::move(command)));
  _conn->write(command_string);
}

// MARK: stream messages

Json::Value stream::_read_message() {
  Json::Value message;
  auto is_heartbeat = [](const Json::Value& parsed_message) {
    return parsed_message.find("notify") != nullptr;
  };
  do {
    std::string payload = _conn->read();
    message = to_json(payload);
    if (is_heartbeat(message)) { _received_healthy_traffic = true; }
  } while (is_heartbeat(message) && !_is_stopping());
  return message;
}

void stream::_process_message() {
  Json::Value message = _read_message();
  if (message.find("notify") != nullptr) {
    // Ignore trailing heartbeat frames received while stopping.
    return;
  }
  const Json::Value* key = message.find("data");
  if (key != nullptr) {
    check_json(key->isArray());
    for (const Json::Value& datum : *key) {
      const Json::Value* service = datum.find("service");
      check_json(service && service->isString());
      if (*service == "CHART_EQUITY") {
        _data_cb(datum);
      } else if (*service == "LEVELONE_EQUITIES") {
        _market_cb(datum);
      } else {
        LOG(ERROR) << "Unknown data service received: " << service->asString();
      }
    }
    return;
  }
  key = message.find("response");
  check_json(key && key->isArray());
  for (const Json::Value& response : *key) {
    const Json::Value* request_id = response.find("requestid");
    check_json(request_id && request_id->isString());
    auto callback_itr = _command_cbs.find(parse_int(request_id->asString()));
    if (callback_itr != _command_cbs.end()) {
      command_callback_type command_callback = std::move(callback_itr->second);
      _command_cbs.erase(callback_itr);
      command_callback(response);
    }
  }
}

// MARK: stream login

void stream::_login() {
  streamer_session_info session = fetch_streamer_session_info(
      [this]() { return fetch_default_session_info(_cancellation); });
  _customer_id = std::move(session.customer_id);
  _correlation_id = std::move(session.correlation_id);

  auto connection =
      std::make_shared<net::websocket>(_options.websocket_options);
  {
    std::lock_guard lock{_state_mutex};
    if (_stopping) return;
    _conn = connection;
  }
  _command_cbs.clear();

  connection->connect(session.socket_url);
  connection->stream().text(true);

  Json::Value parameters{Json::objectValue};
  parameters["Authorization"] = std::move(session.bearer_token);
  parameters["SchwabClientChannel"] = std::move(session.channel);
  parameters["SchwabClientFunctionId"] = std::move(session.function_id);
  Json::Value login_response = Json::nullValue;
  _send_command(
      {.service = "ADMIN",
       .command = "LOGIN",
       .parameters = std::move(parameters)},
      [&login_response](const Json::Value& res) { login_response = res; });

  while (login_response.isNull() && !_is_stopping()) _process_message();
  if (_is_stopping()) return;

  if (!login_response) {
    throw std::runtime_error("Never received login response!");
  }
  check_json(login_response.isObject());
  const Json::Value* service = login_response.find("service");
  const Json::Value* command = login_response.find("command");
  check_json(service && *service == "ADMIN");
  check_json(command && *command == "LOGIN");

  const Json::Value* content = login_response.find("content");
  check_json(content);
  const Json::Value* code = content->find("code");
  check_json(code && code->isInt());
  if (*code != stream_code::SUCCESS) {
    const Json::Value* msg = content->find("msg");
    throw std::runtime_error(
        absl::StrCat(
            "Failed to login to streaming API (",
            code->asInt(),
            "): ",
            msg ? msg->asString() : "unknown"));
  }
}

} // namespace howling::schwab
