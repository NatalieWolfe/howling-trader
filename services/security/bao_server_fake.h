#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "boost/asio.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"

namespace howling::security {

/**
 * @brief Lightweight local HTTP/HTTPS fake OpenBao server for testing.
 */
class bao_server_fake {
public:
  static constexpr std::string_view CLIENT_TOKEN = "test_client_token";

  explicit bao_server_fake(bool configure_flags = true, bool use_ssl = true);
  ~bao_server_fake();

  /**
   * @brief Starts accepting and handling requests on a background thread.
   */
  void start();

  /**
   * @brief Configures how many secret lookups should return 404 before 200.
   */
  void set_secret_not_found_count(int count);

  /**
   * @brief Configures expected AppRole credentials for
   * `/v1/auth/approle/login`.
   */
  void set_approle_credentials(std::string role_id, std::string secret_id);

  /**
   * @brief Sets the lease duration returned on login and renew.
   */
  void set_lease_duration(std::chrono::seconds duration);

  /**
   * @brief Sets whether issued tokens are marked renewable.
   */
  void set_renewable(bool renewable);

  /**
   * @brief Configures how many login attempts fail with `status_code`.
   */
  void set_login_error_count(int count, int status_code = 500);

  /**
   * @brief Configures how many `/v1/auth/token/renew-self` calls return 403.
   */
  void set_renew_forbidden_count(int count);

  /**
   * @brief Configures how many renew calls return `renewable: false`.
   */
  void set_renew_non_renewable_count(int count);

  /**
   * @brief Configures how many renew calls fail with `status_code`.
   */
  void set_renew_error_count(int count, int status_code = 500);

  /**
   * @brief Configures how many non-auth API requests return 403.
   */
  void set_api_forbidden_count(int count);

  /**
   * @brief Requires non-auth API requests to carry the active token.
   */
  void set_require_valid_token(bool require);

  /**
   * @brief Invalidates the currently issued token so future calls return 403.
   */
  void invalidate_token();

  /**
   * @brief Overrides the raw JSON body returned by `/v1/auth/approle/login`.
   */
  void set_login_response_override(std::string body);

  [[nodiscard]] int login_count() const;
  [[nodiscard]] int renew_count() const;
  [[nodiscard]] int api_request_count() const;
  [[nodiscard]] std::string last_auth_token() const;
  [[nodiscard]] std::string last_request_target() const;
  [[nodiscard]] std::string last_request_body() const;

  unsigned short port() const { return _port; }

  /**
   * @brief Returns the PEM-encoded CA certificate when SSL is enabled.
   */
  [[nodiscard]] const std::string& ca_cert_pem() const { return _ca_cert_pem; }

private:
  struct _server_state {
    int secret_not_found_count = 0;
    bool has_expected_credentials = false;
    std::string expected_role_id;
    std::string expected_secret_id;
    std::chrono::seconds lease_duration{3600};
    bool renewable = true;
    int login_error_count = 0;
    int login_error_status = 500;
    std::string login_response_override;
    int renew_forbidden_count = 0;
    int renew_non_renewable_count = 0;
    int renew_error_count = 0;
    int renew_error_status = 500;
    int api_forbidden_count = 0;
    bool require_valid_token = false;
    std::string active_token;
    int login_count = 0;
    int renew_count = 0;
    int api_request_count = 0;
    std::string last_auth_token;
    std::string last_request_target;
    std::string last_request_body;
  };

  boost::asio::io_context _ioc;
  boost::asio::ip::tcp::acceptor _acceptor;
  boost::asio::ssl::context _ssl_ctx;
  bool _use_ssl;
  unsigned short _port;
  std::string _ca_cert_pem;
  mutable std::mutex _state_mutex;
  _server_state _state;
  std::atomic<bool> _stopped = false;
  std::thread _server_thread;
};

} // namespace howling::security
