#include "services/oauth/telegram_poller.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "api/schwab/configuration.h"
#include "api/schwab/oauth.h"
#include "boost/asio/buffer.hpp"
#include "boost/asio/error.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ip/tcp.hpp"
#include "boost/asio/post.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/asio/steady_timer.hpp"
#include "boost/beast/core/error.hpp"
#include "boost/beast/core/flat_buffer.hpp"
#include "boost/beast/core/stream_traits.hpp"
#include "boost/beast/core/tcp_stream.hpp"
#include "boost/beast/http/field.hpp"
#include "boost/beast/http/message.hpp"
#include "boost/beast/http/read.hpp"
#include "boost/beast/http/status.hpp"
#include "boost/beast/http/string_body.hpp"
#include "boost/beast/http/verb.hpp"
#include "boost/beast/http/write.hpp"
#include "boost/beast/version.hpp"
#include "functional/retry.h"
#include "openssl/err.h"
#include "openssl/ssl.h"
#include "services/oauth/auth_service.h"
#include "services/oauth/notification.h"
#include "signaling/cancellation.h"
#include "strings/json.h"
#include "strings/trim.h"
#include "json/value.h"

ABSL_DECLARE_FLAG(std::string, telegram_bot_token);
ABSL_DECLARE_FLAG(std::string, telegram_chat_id);
ABSL_DECLARE_FLAG(std::string, telegram_host);
ABSL_DECLARE_FLAG(uint16_t, telegram_port);

namespace howling::oauth {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;
namespace ssl = ::boost::asio::ssl;

constexpr std::string_view SERVICE_NAME = "schwab";
constexpr std::chrono::seconds IO_STEP_TIMEOUT{15};
constexpr std::chrono::seconds INITIAL_RETRY_BACKOFF{1};
constexpr std::chrono::seconds MAX_RETRY_BACKOFF{30};

// Extracts the leading slash command from a Telegram message, supporting
// optional arguments and group-chat bot mentions, e.g. "/help", "/refresh now",
// "/help@howling_bot", or "/refresh@howling_bot now". Returns an empty
// string_view if not a valid command.
std::string_view parse_command(std::string_view raw_text) {
  const std::string_view text = trim(raw_text);
  if (text.size() < 2 || text.front() != '/') return {};

  std::size_t token_end = 0;
  while (token_end < text.size() &&
         !std::isspace(static_cast<unsigned char>(text[token_end]))) {
    ++token_end;
  }
  const std::string_view token = text.substr(0, token_end);
  const std::size_t at_pos = token.find('@');
  const std::string_view command =
      at_pos == std::string_view::npos ? token : token.substr(0, at_pos);
  if (command.size() < 2) return {};

  // Group-chat bot mention form, e.g. "/refresh@howling_bot" or
  // "/help@howling_bot now". Telegram usernames allow [A-Za-z0-9_].
  if (at_pos != std::string_view::npos) {
    const std::string_view bot_name = token.substr(at_pos + 1);
    if (bot_name.empty()) return {};
    for (unsigned char ch : bot_name) {
      if (!std::isalnum(ch) && ch != '_') return {};
    }
  }
  return command;
}

// Cancels pending I/O and closes the underlying TCP socket of a TLS stream.
void close_socket(ssl::stream<beast::tcp_stream>& stream) {
  beast::tcp_stream& lowest = beast::get_lowest_layer(stream);
  lowest.cancel();
  if (lowest.socket().is_open()) {
    beast::error_code ec;
    lowest.socket().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    lowest.close();
  }
}

// Runs a single asynchronous Boost.Asio operation with timeout and cancellation
// support.
template <typename StartOp, typename CancelOp>
void run_with_timeout(
    asio::io_context& ioc,
    std::chrono::milliseconds timeout,
    const cancellation& cancel,
    StartOp&& start_op,
    CancelOp&& cancel_op) {
  if (cancel.is_cancelled()) {
    throw beast::system_error{asio::error::operation_aborted};
  }

  beast::error_code op_error;
  bool timed_out = false;
  asio::steady_timer timer{ioc};

  ioc.restart();
  if (timeout > std::chrono::milliseconds{0}) {
    timer.expires_after(timeout);
    timer.async_wait([&timed_out, &cancel_op](const beast::error_code& ec) {
      if (!ec) {
        timed_out = true;
        cancel_op();
      }
    });
  }

  start_op([&op_error, &timer](const beast::error_code& ec) {
    op_error = ec;
    timer.cancel();
  });

  {
    cancellation::callback_registration cancel_reg = cancel.on_cancel([&]() {
      asio::post(ioc, [&]() {
        timer.cancel();
        cancel_op();
      });
    });
    ioc.run();
  }

  if (cancel.is_cancelled()) {
    ioc.restart();
    ioc.poll();
    throw beast::system_error{asio::error::operation_aborted};
  }
  if (timed_out) throw beast::system_error{beast::error::timeout};
  if (op_error) throw beast::system_error{op_error};
}

// Configures a TLS client context using either a custom CA PEM or system CAs.
ssl::context make_ssl_context(std::string_view ca_cert_pem) {
  ssl::context ssl_ctx{ssl::context::tls_client};
  if (ca_cert_pem.empty()) {
    ssl_ctx.set_default_verify_paths();
  } else {
    ssl_ctx.add_certificate_authority(asio::buffer(ca_cert_pem));
  }
  ssl_ctx.set_verify_mode(ssl::verify_peer);
  return ssl_ctx;
}

// Resolves `host:port`, opens a TCP connection, and completes the TLS
// handshake.
ssl::stream<beast::tcp_stream> connect_telegram_tls(
    asio::io_context& ioc,
    ssl::context& ssl_ctx,
    const std::string& host,
    const std::string& port,
    const cancellation& cancel) {
  ssl::stream<beast::tcp_stream> stream{ioc, ssl_ctx};
  if (!::SSL_set_tlsext_host_name(stream.native_handle(), host.c_str())) {
    throw beast::system_error{beast::error_code{
        static_cast<int>(::ERR_get_error()), asio::error::get_ssl_category()}};
  }

  // Resolve the telegram host.
  asio::ip::tcp::resolver resolver{ioc};
  asio::ip::tcp::resolver::results_type endpoints;
  run_with_timeout(
      ioc,
      IO_STEP_TIMEOUT,
      cancel,
      [&](auto on_done) {
        resolver.async_resolve(
            host,
            port,
            [&endpoints, done = std::move(on_done)](
                const beast::error_code& ec,
                asio::ip::tcp::resolver::results_type results) mutable {
              endpoints = std::move(results);
              done(ec);
            });
      },
      [&resolver]() { resolver.cancel(); });

  // Connect to telegram server.
  beast::tcp_stream& lowest = beast::get_lowest_layer(stream);
  lowest.expires_never();
  run_with_timeout(
      ioc,
      IO_STEP_TIMEOUT,
      cancel,
      [&](auto on_done) {
        lowest.async_connect(
            endpoints,
            [done = std::move(on_done)](
                const beast::error_code& ec,
                const asio::ip::tcp::resolver::results_type::
                    endpoint_type&) mutable { done(ec); });
      },
      [&stream]() { close_socket(stream); });

  // Perform TLS handshake.
  run_with_timeout(
      ioc,
      IO_STEP_TIMEOUT,
      cancel,
      [&](auto on_done) {
        stream.async_handshake(ssl::stream_base::client, std::move(on_done));
      },
      [&stream]() { close_socket(stream); });

  return stream;
}

// Builds the HTTP POST request for Telegram `getUpdates`.
// See https://core.telegram.org/bots/api#getupdates.
http::request<http::string_body> build_get_updates_request(
    std::string_view host,
    std::string_view token,
    std::int64_t next_offset,
    std::chrono::seconds poll_timeout) {
  Json::Value body(Json::objectValue);
  body["offset"] = static_cast<Json::Int64>(next_offset);
  body["timeout"] = static_cast<Json::Int64>(poll_timeout.count());
  Json::Value allowed_updates(Json::arrayValue);
  allowed_updates.append("message");
  body["allowed_updates"] = std::move(allowed_updates);
  const std::string body_str = to_string(body);

  // Never include the bot token target path in logs or exceptions.
  const std::string target = std::format("/bot{}/getUpdates", token);
  http::request<http::string_body> req{http::verb::post, target, 11};
  req.set(http::field::host, host);
  req.set(http::field::user_agent, BOOST_BEAST_VERSION_STRING);
  req.set(http::field::content_type, "application/json");
  req.set(http::field::content_length, std::to_string(body_str.size()));
  req.body() = body_str;
  return req;
}

// Sends an HTTP request over `stream`, reads the response, and closes TLS.
http::response<http::string_body> exchange_http_request(
    ssl::stream<beast::tcp_stream>& stream,
    asio::io_context& ioc,
    const http::request<http::string_body>& req,
    std::chrono::seconds read_timeout,
    const cancellation& cancel) {
  run_with_timeout(
      ioc,
      IO_STEP_TIMEOUT,
      cancel,
      [&](auto on_done) {
        http::async_write(
            stream,
            req,
            [done = std::move(on_done)](
                const beast::error_code& ec, std::size_t) mutable {
              done(ec);
            });
      },
      [&stream]() { close_socket(stream); });

  beast::flat_buffer buffer;
  http::response<http::string_body> res;
  run_with_timeout(
      ioc,
      read_timeout,
      cancel,
      [&](auto on_done) {
        http::async_read(
            stream,
            buffer,
            res,
            [done = std::move(on_done)](
                const beast::error_code& ec, std::size_t) mutable {
              done(ec);
            });
      },
      [&stream]() { close_socket(stream); });

  beast::error_code shutdown_ec;
  stream.shutdown(shutdown_ec);
  return res;
}

// Validates the HTTP status and JSON envelope of a `getUpdates` response and
// returns its `result` array.
Json::Value
parse_get_updates_response(const http::response<http::string_body>& res) {
  if (res.result() != http::status::ok) {
    throw std::runtime_error(
        std::format(
            "Telegram getUpdates returned HTTP {}.",
            static_cast<int>(res.result())));
  }

  const Json::Value root = to_json(res.body());
  if (!root.isObject() || !root.isMember("ok") || !root["ok"].isBool() ||
      !root["ok"].asBool() || !root.isMember("result") ||
      !root["result"].isArray()) {
    throw std::runtime_error("Invalid Telegram getUpdates response.");
  }
  return root["result"];
}

} // namespace

telegram_poller::telegram_poller(database& db, telegram_poller_options options)
    : _db{db}, _options{std::move(options)} {
  if (_options.poll_timeout < std::chrono::seconds{0}) {
    throw std::invalid_argument("poll_timeout must be non-negative.");
  }
}

void telegram_poller::run(const cancellation& cancel) {
  while (!cancel.is_cancelled()) {
    try {
      backoff(
          {.initial_delay = INITIAL_RETRY_BACKOFF,
           .maximum_delay = MAX_RETRY_BACKOFF,
           .deadline = std::chrono::steady_clock::duration::max(),
           .exponent = 2.0,
           .cancel = cancel},
          [&]() {
            try {
              _poll_once(cancel);
            } catch (const std::exception& e) {
              if (cancel.is_cancelled()) throw;
              LOG(WARNING) << "Telegram polling error: " << e.what();
              throw retriable_error(e.what());
            }
          });
    } catch (const retry_cancelled_error&) {
      break;
    } catch (const std::exception&) {
      if (cancel.is_cancelled()) break;
      throw;
    }
  }
}

void telegram_poller::_poll_once(const cancellation& cancel) {
  if (cancel.is_cancelled()) return;
  check_telegram_flags();

  const std::string token = absl::GetFlag(FLAGS_telegram_bot_token);
  const std::string host = absl::GetFlag(FLAGS_telegram_host);
  const std::string port = std::to_string(absl::GetFlag(FLAGS_telegram_port));

  asio::io_context ioc;
  ssl::context ssl_ctx = make_ssl_context(_options.ca_cert_pem);
  ssl::stream<beast::tcp_stream> stream =
      connect_telegram_tls(ioc, ssl_ctx, host, port, cancel);

  const http::request<http::string_body> req = build_get_updates_request(
      host, token, _next_offset, _options.poll_timeout);
  const http::response<http::string_body> res = exchange_http_request(
      stream, ioc, req, _options.poll_timeout + IO_STEP_TIMEOUT, cancel);

  _process_updates(parse_get_updates_response(res));
}

void telegram_poller::_process_updates(const Json::Value& updates) {
  const std::string expected_chat_id = absl::GetFlag(FLAGS_telegram_chat_id);
  for (const Json::Value& update : updates) {
    if (!update.isObject() || !update.isMember("update_id") ||
        update["update_id"].isBool() || !update["update_id"].isInt64()) {
      LOG(WARNING) << "Ignoring Telegram update without valid int64 update_id.";
      continue;
    }

    const std::int64_t update_id = update["update_id"].asInt64();
    if (update_id < 0 ||
        update_id == std::numeric_limits<std::int64_t>::max()) {
      LOG(WARNING) << "Ignoring Telegram update with out-of-range update_id: "
                   << update_id;
      continue;
    }
    _next_offset = std::max(_next_offset, update_id + 1);

    if (!update.isMember("message") || !update["message"].isObject()) {
      continue;
    }
    const Json::Value& message = update["message"];
    if (!message.isMember("chat") || !message["chat"].isObject() ||
        !message["chat"].isMember("id")) {
      continue;
    }

    const Json::Value& chat_id_value = message["chat"]["id"];
    std::string chat_id;
    if (!chat_id_value.isBool() && chat_id_value.isInt64()) {
      chat_id = std::to_string(chat_id_value.asInt64());
    } else if (!chat_id_value.isBool() && chat_id_value.isUInt64()) {
      chat_id = std::to_string(chat_id_value.asUInt64());
    } else if (chat_id_value.isString()) {
      chat_id = chat_id_value.asString();
    } else {
      LOG(WARNING)
          << "Dropping Telegram message with unsupported chat.id type.";
      continue;
    }

    if (chat_id != expected_chat_id) {
      LOG(WARNING) << "Dropping Telegram message from unauthorized chat_id: "
                   << chat_id;
      continue;
    }

    if (!message.isMember("text") || !message["text"].isString()) continue;

    const std::string text = message["text"].asString();
    const std::string_view command = parse_command(text);
    if (command == "/refresh") {
      try {
        _handle_refresh_command();
      } catch (const std::exception& e) {
        LOG(ERROR) << "Failed to handle Telegram /refresh command: "
                   << e.what();
      }
    } else if (command == "/help") {
      try {
        _handle_help_command();
      } catch (const std::exception& e) {
        LOG(ERROR) << "Failed to handle Telegram /help command: " << e.what();
      }
    }
  }
}

void telegram_poller::_handle_help_command() {
  send_notification(
      "Available commands:\n"
      "/help - Show this help message\n"
      "/refresh - Send a fresh Schwab OAuth authorization link");
}

void telegram_poller::_handle_refresh_command() {
  schwab::check_schwab_flags();
  const std::string notice_token = generate_notice_token();
  _db.save_notice_token(SERVICE_NAME, notice_token).get();

  const std::string login_url = schwab::make_schwab_authorize_url(
      absl::GetFlag(FLAGS_schwab_api_key_id),
      absl::GetFlag(FLAGS_schwab_oauth_redirect_url),
      /*state=*/notice_token);
  send_notification(
      std::format(
          "Authentication required for {}: {}", SERVICE_NAME, login_url));
}

} // namespace howling::oauth
