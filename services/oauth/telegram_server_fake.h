#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "boost/asio.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"

namespace howling::oauth {

/**
 * @brief Lightweight local HTTPS fake Telegram Bot API server for testing.
 */
class telegram_server_fake {
public:
  static constexpr std::string_view BOT_TOKEN = "test_bot_token";
  static constexpr std::string_view CHAT_ID = "test_chat_id";

  struct recorded_request {
    std::string target;
    std::string body;
  };

  explicit telegram_server_fake(bool configure_flags = true);
  ~telegram_server_fake();

  /**
   * @brief Starts accepting and handling requests on a background thread.
   */
  void start();

  /**
   * @brief Enqueues a response for an upcoming `getUpdates` request.
   */
  void enqueue_get_updates_response(std::string body, int status_code = 200);

  /**
   * @brief Configures whether `getUpdates` holds the connection open when no
   * queued response is available until disabled or the server stops.
   */
  void set_hang_get_updates(bool hang);

  /**
   * @brief Configures how many upcoming `sendMessage` requests fail with
   * `status_code`.
   */
  void set_send_message_error_count(
      int count, int status_code = 500, std::string body = "simulated error");

  /**
   * @brief Blocks until at least `count` requests have been recorded or
   * `timeout` expires.
   */
  bool wait_for_request_count(
      std::size_t count, std::chrono::milliseconds timeout) const;

  unsigned short port() const { return _port; }

  /**
   * @brief Returns the PEM-encoded CA certificate used by the TLS server.
   */
  [[nodiscard]] const std::string& ca_cert_pem() const { return _ca_cert_pem; }

  [[nodiscard]] std::string last_request_body() const;
  [[nodiscard]] std::string last_request_target() const;
  [[nodiscard]] std::vector<recorded_request> requests() const;
  [[nodiscard]] std::size_t request_count() const;

private:
  struct _queued_response {
    int status_code = 200;
    std::string body;
  };

  struct _server_state {
    std::vector<recorded_request> requests;
    std::deque<_queued_response> get_updates_responses;
    bool hang_get_updates = false;
    int send_message_error_count = 0;
    int send_message_error_status = 500;
    std::string send_message_error_body = "simulated error";
  };

  boost::asio::io_context _ioc;
  boost::asio::ip::tcp::acceptor _acceptor;
  boost::asio::ssl::context _ssl_ctx;
  unsigned short _port;
  std::string _ca_cert_pem;
  mutable std::mutex _state_mutex;
  mutable std::condition_variable _state_cv;
  _server_state _state;
  std::atomic<bool> _stopped = false;
  std::jthread _server_thread;
};

} // namespace howling::oauth
