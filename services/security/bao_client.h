#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "boost/beast/http/message_fwd.hpp"
#include "boost/beast/http/string_body_fwd.hpp"
#include "services/security.h"
#include "services/security/certificate_bundle.h"
#include "json/value.h"

namespace howling::security {

/**
 * @brief Client for interacting with the OpenBao API.
 *
 * Supports static token authentication (`--bao_token`), AppRole authentication
 * with background token renewal (`--bao_role_id_file` and
 * `--bao_secret_id_file`), or unauthenticated requests when neither is set.
 * This class is internally synchronized for concurrent callers.
 */
class bao_client : public howling::security_client {
public:
  bao_client();
  ~bao_client() override;

  bao_client(const bao_client&) = delete;
  bao_client& operator=(const bao_client&) = delete;

  /**
   * @brief Blocks until OpenBao is ready and authenticated (if configured).
   *
   * Probes `/v1/sys/health` with exponential backoff until ready, then performs
   * AppRole login if configured (failing fast on HTTP 400/403 bad credentials)
   * and starts the background token renewal thread when applicable.
   *
   * @param timeout The maximum amount of time to wait.
   *
   * @throws std::invalid_argument if only one of `--bao_role_id_file` or
   * `--bao_secret_id_file` is set.
   * @throws std::runtime_error if the timeout is reached or login fails.
   */
  void wait_for_ready(std::chrono::milliseconds timeout) override;

  /**
   * @brief Retrieves a secret from the KV-v2 engine.
   *
   * @param path The path to the secret (e.g., "howling/prod/telegram").
   * @return The secret data as a Json::Value.
   *
   * @throws std::runtime_error on failure.
   */
  [[nodiscard]] Json::Value get_secret(std::string_view path) override;

  /**
   * @brief Encrypts data using the Transit engine.
   *
   * @param key_name The name of the encryption key in the Transit engine.
   * @param plaintext The data to encrypt.
   * @return The ciphertext returned by OpenBao.
   *
   * @throws std::runtime_error on failure.
   */
  [[nodiscard]] std::string
  encrypt(std::string_view key_name, std::string_view plaintext) override;

  /**
   * @brief Decrypts data using the Transit engine.
   *
   * @param key_name The name of the encryption key in the Transit engine.
   * @param ciphertext The data to decrypt.
   * @return The decrypted plaintext.
   *
   * @throws std::runtime_error on failure.
   */
  [[nodiscard]] std::string
  decrypt(std::string_view key_name, std::string_view ciphertext) override;

  /**
   * @brief Issues a TLS certificate from the PKI engine.
   *
   * @param role        The PKI role name.
   * @param common_name The certificate common name.
   * @return The issued certificate bundle.
   *
   * @throws std::runtime_error on failure.
   */
  [[nodiscard]] certificate_bundle create_certificate(
      std::string_view role, std::string_view common_name) override;

  /**
   * @brief Retrieves the root CA certificate in PEM format.
   *
   * @return The PEM-encoded CA certificate.
   *
   * @throws std::runtime_error on failure.
   */
  [[nodiscard]] std::string get_ca_certificate() override;

private:
  struct _login_result {
    std::string token;
    std::chrono::seconds lease_duration{0};
    bool renewable = false;
  };

  // Returns true if AppRole authentication flags are configured.
  bool _use_approle() const;

  // Returns the active bearer token from flags or AppRole state.
  std::string _current_token() const;

  // Ensures an AppRole token has been acquired before making API calls.
  void _ensure_token();

  // Re-authenticates via AppRole if the active token still matches
  // `failed_token`, returning the active token.
  std::string _reauthenticate(std::string_view failed_token);

  // Logs in via AppRole and updates token state. Callers must hold
  // `_auth_mutex`.
  void _login_unsafe();

  // Retries AppRole login with exponential backoff until `timeout` expires.
  void _login_approle_with_retry(std::chrono::milliseconds timeout);

  // Stores a login result and starts the background renewal thread if needed.
  void _apply_login_result(const _login_result& result);

  // Background loop that renews or re-acquires the AppRole token before expiry.
  void _renewal_loop();

  // Performs a single token renewal or re-login attempt, returning an optional
  // sleep override for retry backoff.
  std::optional<std::chrono::milliseconds> _renew_or_relogin_once();

  // Re-authenticates via AppRole and returns a retry sleep override when the
  // new token is not renewable. Callers must hold `_auth_mutex`.
  std::optional<std::chrono::milliseconds> _relogin_unsafe();

  // Sends a GET request, re-authenticating once on HTTP 403 when using AppRole.
  boost::beast::http::response<boost::beast::http::string_body>
  _get_with_approle_retry(std::string_view target, bool use_approle);

  // Sends a POST request, re-authenticating once on HTTP 403 when using
  // AppRole.
  boost::beast::http::response<boost::beast::http::string_body>
  _post_with_approle_retry(
      std::string_view target, const Json::Value& body, bool use_approle);

  // Parses the `auth` payload returned by OpenBao login and renew endpoints.
  static _login_result
  _parse_auth_response(std::string_view response_body, bool require_token);

  std::mutex _auth_mutex;
  mutable std::mutex _token_mutex;
  std::condition_variable _stop_cv;
  bool _stop_requested = false;
  std::string _token;
  std::chrono::seconds _lease_duration{0};
  bool _renewable = false;
  std::chrono::steady_clock::time_point _token_expires_at;
  std::jthread _renewal_thread;
};

} // namespace howling::security
