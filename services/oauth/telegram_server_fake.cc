#include "services/oauth/telegram_server_fake.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "boost/asio.hpp"
#include "boost/asio/buffer.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"
#include "net/test_tls_cert.h"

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

} // namespace

telegram_server_fake::telegram_server_fake(bool configure_flags)
    : _acceptor(_ioc, {asio::ip::make_address("127.0.0.1"), 0}),
      _ssl_ctx(ssl::context::tlsv12_server) {
  _port = _acceptor.local_endpoint().port();
  net::testing::self_signed_cert cert = net::testing::make_self_signed_cert();
  _ca_cert_pem = cert.cert_pem;
  _ssl_ctx.use_certificate_chain(asio::buffer(cert.cert_pem));
  _ssl_ctx.use_private_key(asio::buffer(cert.key_pem), ssl::context::pem);

  if (configure_flags) {
    absl::SetFlag(&FLAGS_telegram_bot_token, std::string{BOT_TOKEN});
    absl::SetFlag(&FLAGS_telegram_chat_id, std::string{CHAT_ID});
    absl::SetFlag(&FLAGS_telegram_host, "127.0.0.1");
    absl::SetFlag(&FLAGS_telegram_port, _port);
  }
}

telegram_server_fake::~telegram_server_fake() {
  _stopped.store(true);
  _state_cv.notify_all();
  beast::error_code ec;
  _acceptor.cancel(ec);
  _acceptor.close(ec);
  asio::ip::tcp::socket wake_socket(_ioc);
  wake_socket.connect({asio::ip::make_address("127.0.0.1"), _port}, ec);
  if (_server_thread.joinable()) _server_thread.join();
}

void telegram_server_fake::start() {
  _server_thread = std::jthread([this]() {
    try {
      while (!_stopped.load()) {
        beast::error_code ec;
        asio::ip::tcp::socket socket(_ioc);
        _acceptor.accept(socket, ec);
        if (ec || _stopped.load()) return;

        ssl::stream<beast::tcp_stream> stream(std::move(socket), _ssl_ctx);
        stream.handshake(ssl::stream_base::server, ec);
        if (ec) continue;

        beast::flat_buffer buffer;
        http::request<http::string_body> req;
        http::read(stream, buffer, req, ec);
        if (ec) continue;

        const std::string target{req.target()};
        http::response<http::string_body> res{http::status::ok, req.version()};
        res.set(http::field::content_type, "application/json");

        bool abort_connection = false;
        {
          std::unique_lock<std::mutex> lock(_state_mutex);
          _state.requests.push_back(
              recorded_request{.target = target, .body = req.body()});
          _state_cv.notify_all();

          if (target.ends_with("/getUpdates")) {
            if (!_state.get_updates_responses.empty()) {
              _queued_response queued =
                  std::move(_state.get_updates_responses.front());
              _state.get_updates_responses.pop_front();
              res.result(static_cast<http::status>(queued.status_code));
              res.body() = std::move(queued.body);
            } else if (_state.hang_get_updates) {
              _state_cv.wait(lock, [this]() {
                return !_state.hang_get_updates || _stopped.load();
              });
              if (_stopped.load()) {
                abort_connection = true;
              } else {
                res.body() = R"json({"ok":true,"result":[]})json";
              }
            } else {
              res.body() = R"json({"ok":true,"result":[]})json";
            }
          } else if (_state.send_message_error_count > 0) {
            --_state.send_message_error_count;
            res.result(
                static_cast<http::status>(_state.send_message_error_status));
            res.body() = _state.send_message_error_body;
          } else {
            res.body() = R"json({"ok":true})json";
          }
        }

        if (abort_connection) {
          beast::get_lowest_layer(stream).close();
          continue;
        }

        res.prepare_payload();
        http::write(stream, res, ec);
        if (ec) continue;

        stream.shutdown(ec);
      }
    } catch (...) {}
  });
}

void telegram_server_fake::enqueue_get_updates_response(
    std::string body, int status_code) {
  {
    std::lock_guard<std::mutex> lock(_state_mutex);
    _state.get_updates_responses.push_back(
        _queued_response{.status_code = status_code, .body = std::move(body)});
  }
  _state_cv.notify_all();
}

void telegram_server_fake::set_hang_get_updates(bool hang) {
  {
    std::lock_guard<std::mutex> lock(_state_mutex);
    _state.hang_get_updates = hang;
  }
  _state_cv.notify_all();
}

void telegram_server_fake::set_send_message_error_count(
    int count, int status_code, std::string body) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.send_message_error_count = count;
  _state.send_message_error_status = status_code;
  _state.send_message_error_body = std::move(body);
}

bool telegram_server_fake::wait_for_request_count(
    std::size_t count, std::chrono::milliseconds timeout) const {
  std::unique_lock<std::mutex> lock(_state_mutex);
  return _state_cv.wait_for(lock, timeout, [this, count]() {
    return _state.requests.size() >= count;
  });
}

std::string telegram_server_fake::last_request_body() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  if (_state.requests.empty()) return "";
  return _state.requests.back().body;
}

std::string telegram_server_fake::last_request_target() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  if (_state.requests.empty()) return "";
  return _state.requests.back().target;
}

std::vector<telegram_server_fake::recorded_request>
telegram_server_fake::requests() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.requests;
}

std::size_t telegram_server_fake::request_count() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.requests.size();
}

} // namespace howling::oauth
