#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "boost/asio.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"
#include "net/test_tls_cert.h"
#include "json/value.h"

namespace howling::security {

/**
 * @brief In-process HTTP/HTTPS fake OpenBao server for tests.
 *
 * Thread-compatible: configure secrets and PKI options before calling start().
 */
class bao_server_fake {
public:
  static constexpr std::string_view CLIENT_TOKEN = "test_client_token";

  explicit bao_server_fake(bool configure_flags = true, bool use_ssl = true);
  ~bao_server_fake();

  void start();
  void set_secret_not_found_count(int count) {
    _secret_not_found_count = count;
  }

  /**
   * @brief Registers custom JSON returned under `{"data":{"data": <data>}}`
   * for `/v1/secret/data/<path>`.
   *
   * Must be called before `start()`. Unregistered paths return the default
   * `{"key":"value"}` payload.
   *
   * @param path Secret path relative to `/v1/secret/data/`.
   * @param data JSON payload returned for the secret.
   *
   * @throws std::invalid_argument If `path` is empty.
   * @throws std::logic_error If called after `start()`.
   */
  void set_secret(std::string_view path, const Json::Value& data);

  /**
   * @brief Enables returning valid self-signed PEM certificates on
   * `/v1/pki/issue/` requests instead of placeholder strings.
   *
   * Must be called before `start()`.
   *
   * @throws std::logic_error If called after `start()`.
   */
  void enable_valid_pki_certificates();

  unsigned short port() const { return _port; }
  /**
   * @brief Returns the PEM-encoded CA certificate when SSL is enabled.
   */
  [[nodiscard]] const std::string& ca_cert_pem() const { return _ca_cert_pem; }
  const std::string& last_request_body() const { return _last_request_body; }

private:
  boost::asio::io_context _ioc;
  boost::asio::ip::tcp::acceptor _acceptor;
  boost::asio::ssl::context _ssl_ctx;
  bool _use_ssl;
  unsigned short _port;
  std::string _ca_cert_pem;
  int _secret_not_found_count = 0;
  std::unordered_map<std::string, Json::Value> _secrets;
  std::optional<net::testing::self_signed_cert> _pki_cert;
  std::atomic<bool> _stopped = false;
  std::string _last_request_body;
  std::thread _server_thread;
};

} // namespace howling::security
