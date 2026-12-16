#include "services/security/bao_client.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "absl/strings/escaping.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "boost/beast/http.hpp"
#include "boost/url/parse.hpp"
#include "boost/url/url.hpp"
#include "files/files.h"
#include "functional/retry.h"
#include "net/connect.h"
#include "net/request.h"
#include "net/url.h"
#include "services/security/certificate_bundle.h"
#include "strings/json.h"
#include "strings/trim.h"
#include "time/conversion.h"
#include "json/value.h"

ABSL_FLAG(
    std::string,
    bao_address,
    "http://127.0.0.1:8200",
    "OpenBao server address.");

ABSL_FLAG(
    std::string,
    bao_token,
    "",
    "OpenBao token to include in requests. Takes precedence over AppRole "
    "authentication.");

ABSL_FLAG(
    std::string,
    bao_role_id_file,
    "",
    "Path to file containing the OpenBao AppRole role_id.");

ABSL_FLAG(
    std::string,
    bao_secret_id_file,
    "",
    "Path to file containing the OpenBao AppRole secret_id.");

ABSL_FLAG(
    bool,
    bao_shutdown_on_destroy,
    false,
    "Instruct the Bao API proxy to shutdown when the client is destroyed.");

ABSL_FLAG(
    absl::Duration,
    bao_secret_retry_timeout,
    absl::Seconds(30),
    "Maximum time to retry fetching a secret when OpenBao returns 404.");

namespace howling::security {
namespace {

namespace http = ::boost::beast::http;
namespace urls = ::boost::urls;

using ::std::chrono::duration_cast;
using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::std::chrono::steady_clock;

constexpr milliseconds MIN_RENEWAL_SLEEP{50};
constexpr milliseconds MIN_RENEWAL_BACKOFF{50};
constexpr milliseconds MAX_RENEWAL_BACKOFF{5000};
constexpr seconds NON_RENEWABLE_RETRY_DELAY{5};

struct approle_credentials {
  std::string role_id;
  std::string secret_id;
};

// Base case for variadic nested JSON object lookup.
const Json::Value* get_or_null(const Json::Value& value) {
  return &value;
}

// Walks nested JSON object keys, returning nullptr if any key is missing.
template <typename... Args>
const Json::Value*
get_or_null(const Json::Value& value, std::string_view key, Args&&... args) {
  const Json::Value* next_value = value.isObject()
      ? value.find(key.data(), key.data() + key.size())
      : nullptr;
  return next_value ? get_or_null(*next_value, std::forward<Args>(args)...)
                    : nullptr;
}

// Computes the retry backoff duration after a failed token renewal attempt.
milliseconds compute_renewal_backoff(seconds lease_duration) {
  return std::clamp(
      duration_cast<milliseconds>(lease_duration) / 4,
      MIN_RENEWAL_BACKOFF,
      MAX_RENEWAL_BACKOFF);
}

// Parses the configured OpenBao address into a connection URL.
net::url make_bao_url() {
  urls::url url = urls::parse_uri(absl::GetFlag(FLAGS_bao_address)).value();
  net::url bao_url{.service = url.port(), .host = url.host()};
  if (bao_url.service.empty()) {
    bao_url.service = url.scheme() == "https" ? "443" : "80";
  }
  return bao_url;
}

// Builds HTTP headers including `X-Vault-Token` when a token is provided.
net::headers_map make_bao_headers(std::string_view token) {
  net::headers_map headers;
  if (!token.empty()) headers.emplace("X-Vault-Token", std::string(token));
  return headers;
}

// Sends an HTTP GET request to OpenBao.
http::response<http::string_body>
get_bao(std::string_view target, std::string_view token) {
  net::url bao_url = make_bao_url();
  // TODO: #106 - Check the url scheme and use a secure connection if it is
  // https.
  std::unique_ptr<net::insecure_connection> conn =
      net::make_insecure_connection(bao_url);
  return net::get({
      .conn = *conn,
      .host = bao_url.host,
      .target = target,
      .headers = make_bao_headers(token),
  });
}

// Sends an HTTP POST request with a JSON body to OpenBao.
http::response<http::string_body> post_bao(
    std::string_view target, const Json::Value& body, std::string_view token) {
  net::url bao_url = make_bao_url();
  std::unique_ptr<net::insecure_connection> conn =
      net::make_insecure_connection(bao_url);
  return net::post({
      .conn = *conn,
      .host = bao_url.host,
      .target = target,
      .headers = make_bao_headers(token),
      .body = body,
  });
}

// Throws if the OpenBao HTTP response status is not 200 OK.
void check_response(
    const http::response<http::string_body>& res, std::string_view action) {
  if (res.result() != http::status::ok) {
    throw std::runtime_error(
        std::format(
            "Failed to {} via OpenBao: {} {}",
            action,
            static_cast<int>(res.result()),
            res.body()));
  }
}

// Reads and trims AppRole role_id and secret_id from their configured files.
approle_credentials read_approle_credentials() {
  const std::string role_id_file = absl::GetFlag(FLAGS_bao_role_id_file);
  const std::string secret_id_file = absl::GetFlag(FLAGS_bao_secret_id_file);
  const std::string raw_role_id = files::read_file(role_id_file);
  const std::string raw_secret_id = files::read_file(secret_id_file);
  std::string role_id(howling::trim(raw_role_id));
  std::string secret_id(howling::trim(raw_secret_id));
  if (role_id.empty()) {
    throw std::runtime_error(
        std::format("OpenBao AppRole role_id file is empty: {}", role_id_file));
  }
  if (secret_id.empty()) {
    throw std::runtime_error(
        std::format(
            "OpenBao AppRole secret_id file is empty: {}", secret_id_file));
  }
  return {
      .role_id = std::move(role_id),
      .secret_id = std::move(secret_id),
  };
}

} // namespace

bao_client::bao_client() = default;

bao_client::~bao_client() {
  {
    std::lock_guard<std::mutex> lock(_token_mutex);
    _stop_requested = true;
  }
  _stop_cv.notify_all();
  if (_renewal_thread.joinable()) _renewal_thread.join();

  if (absl::GetFlag(FLAGS_bao_shutdown_on_destroy)) {
    try {
      post_bao("/agent/v1/quit", Json::objectValue, _current_token());
    } catch (const std::exception& e) {
      LOG(WARNING) << "Error shutting down Bao sidecar: " << e.what();
    } catch (...) {
      LOG(WARNING) << "Unknown error shutting down Bao sidecar.";
    }
  }
}

void bao_client::wait_for_ready(milliseconds timeout) {
  const bool use_approle = _use_approle();
  int connection_failure_count = 0;
  int status_failure_count = 0;
  const steady_clock::time_point start = steady_clock::now();

  backoff_options options{.maximum_delay = seconds{10}, .deadline = timeout};
  try {
    backoff(options, [&]() {
      http::response<http::string_body> response;
      try {
        response = get_bao("/v1/sys/health", /*token=*/"");
      } catch (const std::exception& e) {
        // Ignore connection errors and retry.
        ++connection_failure_count;
        throw retriable_error(e.what());
      } catch (...) {
        LOG(INFO) << "Unknown connection error waiting for bao to start.";
        ++connection_failure_count;
        throw retriable_error("Unknown connection error.");
      }

      if (status_failure_count == 0) {
        LOG(INFO)
            << "Established connection in "
            << duration_cast<milliseconds>(steady_clock::now() - start).count()
            << " milliseconds after " << connection_failure_count
            << " connection failures.";
      }
      if (response.result() == http::status::ok) {
        LOG(INFO)
            << "Successful Bao health check in "
            << duration_cast<milliseconds>(steady_clock::now() - start).count()
            << " milliseconds after " << connection_failure_count
            << " connection failures and " << status_failure_count
            << " status check failures.";
        return;
      }
      ++status_failure_count;
      LOG(INFO) << "Failed to get bao status: " << response.result_int();
      throw retriable_error(
          std::format("Failed to get bao status: {}", response.result_int()));
    });
  } catch (const retry_exceeded_error&) {
    LOG(ERROR)
        << "Failed to connect to Bao after "
        << duration_cast<milliseconds>(steady_clock::now() - start).count()
        << " milliseconds with " << connection_failure_count
        << " connection failures and " << status_failure_count
        << " status check failures.";
    throw std::runtime_error(
        "Timed out waiting for OpenBao proxy to be ready.");
  }

  if (!use_approle) return;

  const milliseconds elapsed =
      duration_cast<milliseconds>(steady_clock::now() - start);
  const milliseconds remaining =
      std::max(milliseconds::zero(), timeout - elapsed);
  _login_approle_with_retry(remaining);
}

Json::Value bao_client::get_secret(std::string_view path) {
  const bool use_approle = _use_approle();
  if (use_approle) _ensure_token();
  const std::string target = absl::StrCat("/v1/secret/data/", path);
  backoff_options options{
      .deadline = to_std_chrono(absl::GetFlag(FLAGS_bao_secret_retry_timeout))};
  return backoff(options, [&]() {
    http::response<http::string_body> res =
        _get_with_approle_retry(target, use_approle);
    if (res.result() == http::status::not_found) {
      throw retriable_error(
          std::format(
              "Failed to retrieve secret via OpenBao: {} {}",
              static_cast<int>(res.result()),
              res.body()));
    }
    check_response(res, "retrieve secret");
    const Json::Value response = to_json(res.body());
    const Json::Value* inner_data = get_or_null(response, "data", "data");
    if (!inner_data) {
      throw std::runtime_error(
          "OpenBao secret response missing 'data.data' field.");
    }
    return *inner_data;
  });
}

std::string
bao_client::encrypt(std::string_view key_name, std::string_view plaintext) {
  if (plaintext.empty()) return "";
  const bool use_approle = _use_approle();
  if (use_approle) _ensure_token();
  Json::Value body;
  body["plaintext"] = absl::Base64Escape(plaintext);
  const http::response<http::string_body> res = _post_with_approle_retry(
      absl::StrCat("/v1/transit/encrypt/", key_name), body, use_approle);
  check_response(res, "encrypt data");
  const Json::Value response = to_json(res.body());
  const Json::Value* ciphertext = get_or_null(response, "data", "ciphertext");
  if (!ciphertext || !ciphertext->isString()) {
    throw std::runtime_error(
        "OpenBao encrypt response missing 'data.ciphertext' string.");
  }
  return ciphertext->asString();
}

std::string
bao_client::decrypt(std::string_view key_name, std::string_view ciphertext) {
  if (ciphertext.empty()) return "";
  const bool use_approle = _use_approle();
  if (use_approle) _ensure_token();
  Json::Value body;
  body["ciphertext"] = std::string(ciphertext);
  const http::response<http::string_body> res = _post_with_approle_retry(
      absl::StrCat("/v1/transit/decrypt/", key_name), body, use_approle);
  check_response(res, "decrypt data");

  const Json::Value response = to_json(res.body());
  const Json::Value* encoded_plaintext =
      get_or_null(response, "data", "plaintext");
  if (!encoded_plaintext || !encoded_plaintext->isString()) {
    throw std::runtime_error(
        "OpenBao decrypt response missing 'data.plaintext' string.");
  }
  std::string plaintext;
  if (!absl::Base64Unescape(encoded_plaintext->asString(), &plaintext)) {
    throw std::runtime_error("Failed to base64 decode plaintext from OpenBao.");
  }
  return plaintext;
}

certificate_bundle bao_client::create_certificate(
    std::string_view role, std::string_view common_name) {
  const bool use_approle = _use_approle();
  if (use_approle) _ensure_token();
  Json::Value body;
  body["common_name"] = std::string{common_name};
  const http::response<http::string_body> res = _post_with_approle_retry(
      absl::StrCat("/v1/pki/issue/", role), body, use_approle);
  check_response(res, "create certificate");

  const Json::Value response = to_json(res.body());
  const Json::Value* data_itr = get_or_null(response, "data");
  if (!data_itr || !data_itr->isObject()) {
    throw std::runtime_error("No `data` element in response from OpenBao!");
  }

  const Json::Value* cert_itr = get_or_null(*data_itr, "certificate");
  const Json::Value* private_key_itr = get_or_null(*data_itr, "private_key");
  const Json::Value* ca_chain_itr = get_or_null(*data_itr, "ca_chain");
  if (!cert_itr || !cert_itr->isString() || !private_key_itr ||
      !private_key_itr->isString() || !ca_chain_itr ||
      !ca_chain_itr->isArray()) {
    throw std::runtime_error(
        "Unexpected response body. Missing required field(s).");
  }

  certificate_bundle bundle{
      .certificate = cert_itr->asString(),
      .private_key = private_key_itr->asString(),
  };
  bundle.ca_chain = absl::StrCat(bundle.certificate, "\n");
  for (const Json::Value& ca : *ca_chain_itr) {
    if (!ca.isString()) {
      throw std::runtime_error(
          "Unexpected response body. Invalid `ca_chain` entry.");
    }
    absl::StrAppend(&bundle.ca_chain, ca.asString(), "\n");
  }

  return bundle;
}

std::string bao_client::get_ca_certificate() {
  const bool use_approle = _use_approle();
  if (use_approle) _ensure_token();
  const http::response<http::string_body> res =
      _get_with_approle_retry("/v1/pki/ca/pem", use_approle);
  check_response(res, "get root certificate");
  return res.body();
}

bool bao_client::_use_approle() const {
  if (!absl::GetFlag(FLAGS_bao_token).empty()) return false;
  const std::string role_id_file = absl::GetFlag(FLAGS_bao_role_id_file);
  const std::string secret_id_file = absl::GetFlag(FLAGS_bao_secret_id_file);
  if (role_id_file.empty() && secret_id_file.empty()) return false;
  if (role_id_file.empty() || secret_id_file.empty()) {
    throw std::invalid_argument(
        "Both --bao_role_id_file and --bao_secret_id_file must be set when "
        "using OpenBao AppRole authentication.");
  }
  return true;
}

std::string bao_client::_current_token() const {
  const std::string flag_token = absl::GetFlag(FLAGS_bao_token);
  if (!flag_token.empty()) return flag_token;
  std::lock_guard<std::mutex> lock(_token_mutex);
  return _token;
}

void bao_client::_ensure_token() {
  {
    std::lock_guard<std::mutex> lock(_token_mutex);
    if (!_token.empty()) return;
  }
  std::lock_guard<std::mutex> auth_lock(_auth_mutex);
  {
    // Re-check token after locking the auth mutex.
    std::lock_guard<std::mutex> lock(_token_mutex);
    if (!_token.empty()) return;
  }
  _login_unsafe();
}

std::string bao_client::_reauthenticate(std::string_view failed_token) {
  std::lock_guard<std::mutex> auth_lock(_auth_mutex);
  {
    // Re-check in case another thread already refreshed the token.
    std::lock_guard<std::mutex> lock(_token_mutex);
    if (!_token.empty() && _token != failed_token) return _token;
  }
  _login_unsafe();
  std::lock_guard<std::mutex> lock(_token_mutex);
  return _token;
}

void bao_client::_login_unsafe() {
  const approle_credentials creds = read_approle_credentials();
  Json::Value body(Json::objectValue);
  body["role_id"] = creds.role_id;
  body["secret_id"] = creds.secret_id;
  const http::response<http::string_body> res =
      post_bao("/v1/auth/approle/login", body, /*token=*/"");
  check_response(res, "login via AppRole");
  _apply_login_result(_parse_auth_response(res.body(), /*require_token=*/true));
}

void bao_client::_login_approle_with_retry(milliseconds timeout) {
  backoff_options options{.maximum_delay = seconds{10}, .deadline = timeout};
  try {
    backoff(options, [&]() {
      std::lock_guard<std::mutex> auth_lock(_auth_mutex);
      const approle_credentials creds = read_approle_credentials();
      Json::Value body(Json::objectValue);
      body["role_id"] = creds.role_id;
      body["secret_id"] = creds.secret_id;

      http::response<http::string_body> res;
      try {
        res = post_bao("/v1/auth/approle/login", body, /*token=*/"");
      } catch (const std::exception& e) {
        throw retriable_error(e.what());
      } catch (...) {
        throw retriable_error("Unknown error during OpenBao AppRole login.");
      }

      if (res.result() == http::status::bad_request ||
          res.result() == http::status::forbidden) {
        check_response(res, "login via AppRole");
      }
      if (res.result_int() >= 500) {
        throw retriable_error(
            std::format(
                "OpenBao AppRole login returned {}: {}",
                res.result_int(),
                res.body()));
      }
      check_response(res, "login via AppRole");
      _apply_login_result(
          _parse_auth_response(res.body(), /*require_token=*/true));
    });
  } catch (const retry_exceeded_error& e) {
    throw std::runtime_error(
        std::format(
            "Timed out logging in to OpenBao via AppRole: {}", e.what()));
  }
}

void bao_client::_apply_login_result(const _login_result& result) {
  std::lock_guard<std::mutex> lock(_token_mutex);
  _token = result.token;
  _lease_duration = result.lease_duration;
  _renewable = result.renewable;
  _token_expires_at = result.lease_duration > seconds{0}
      ? steady_clock::now() + result.lease_duration
      : steady_clock::now();
  if (_renewable && _lease_duration > seconds{0} && !_stop_requested &&
      !_renewal_thread.joinable()) {
    _renewal_thread = std::jthread([this]() { _renewal_loop(); });
  }
}

void bao_client::_renewal_loop() {
  std::optional<milliseconds> next_sleep_override;
  while (true) {
    {
      std::unique_lock<std::mutex> lock(_token_mutex);
      if (_stop_requested) return;
      const milliseconds sleep_duration = next_sleep_override
          ? *next_sleep_override
          : std::max(
                MIN_RENEWAL_SLEEP,
                duration_cast<milliseconds>(_lease_duration) * 2 / 3);
      next_sleep_override.reset();
      if (_stop_cv.wait_for(
              lock, sleep_duration, [this]() { return _stop_requested; })) {
        return;
      }
    }

    next_sleep_override = _renew_or_relogin_once();
  }
}

std::optional<milliseconds> bao_client::_renew_or_relogin_once() {
  std::lock_guard<std::mutex> auth_lock(_auth_mutex);
  std::string current_token;
  seconds lease_duration{0};
  bool renewable = false;
  steady_clock::time_point expires_at;
  {
    std::lock_guard<std::mutex> lock(_token_mutex);
    if (_stop_requested) return std::nullopt;
    current_token = _token;
    lease_duration = _lease_duration;
    renewable = _renewable;
    expires_at = _token_expires_at;
  }

  try {
    if (steady_clock::now() >= expires_at || !renewable ||
        lease_duration <= seconds{0}) {
      return _relogin_unsafe();
    }

    const http::response<http::string_body> res =
        post_bao("/v1/auth/token/renew-self", Json::objectValue, current_token);
    if (res.result() == http::status::ok) {
      const _login_result renewed =
          _parse_auth_response(res.body(), /*require_token=*/false);
      if (!renewed.renewable || renewed.lease_duration <= seconds{0}) {
        return _relogin_unsafe();
      }
      std::lock_guard<std::mutex> lock(_token_mutex);
      if (!renewed.token.empty()) _token = renewed.token;
      _lease_duration = renewed.lease_duration;
      _renewable = renewed.renewable;
      _token_expires_at = steady_clock::now() + renewed.lease_duration;
      return std::nullopt;
    }
    if (res.result() == http::status::bad_request ||
        res.result() == http::status::forbidden) {
      return _relogin_unsafe();
    }
    LOG(WARNING) << "OpenBao token renewal returned status " << res.result_int()
                 << ": " << res.body();
    return compute_renewal_backoff(lease_duration);
  } catch (const std::exception& e) {
    LOG(WARNING) << "Error renewing OpenBao token: " << e.what();
    return compute_renewal_backoff(lease_duration);
  } catch (...) {
    LOG(WARNING) << "Unknown error renewing OpenBao token.";
    return compute_renewal_backoff(lease_duration);
  }
}

std::optional<milliseconds> bao_client::_relogin_unsafe() {
  _login_unsafe();
  std::lock_guard<std::mutex> lock(_token_mutex);
  if (!_renewable || _lease_duration <= seconds{0}) {
    return NON_RENEWABLE_RETRY_DELAY;
  }
  return std::nullopt;
}

http::response<http::string_body>
bao_client::_get_with_approle_retry(std::string_view target, bool use_approle) {
  std::string token = _current_token();
  http::response<http::string_body> res = get_bao(target, token);
  if (use_approle && res.result() == http::status::forbidden) {
    token = _reauthenticate(token);
    res = get_bao(target, token);
  }
  return res;
}

http::response<http::string_body> bao_client::_post_with_approle_retry(
    std::string_view target, const Json::Value& body, bool use_approle) {
  std::string token = _current_token();
  http::response<http::string_body> res = post_bao(target, body, token);
  if (use_approle && res.result() == http::status::forbidden) {
    token = _reauthenticate(token);
    res = post_bao(target, body, token);
  }
  return res;
}

bao_client::_login_result bao_client::_parse_auth_response(
    std::string_view response_body, bool require_token) {
  const Json::Value response = to_json(response_body);
  const Json::Value* auth = get_or_null(response, "auth");
  if (!auth || !auth->isObject()) {
    throw std::runtime_error("OpenBao auth response missing 'auth' object.");
  }
  _login_result result;
  if (const Json::Value* token = get_or_null(*auth, "client_token");
      token && !token->isNull()) {
    if (!token->isString()) {
      throw std::runtime_error(
          "OpenBao auth response 'auth.client_token' must be a string.");
    }
    result.token = token->asString();
  }
  if (require_token && result.token.empty()) {
    throw std::runtime_error(
        "OpenBao AppRole login response missing 'auth.client_token'.");
  }
  if (const Json::Value* lease = get_or_null(*auth, "lease_duration");
      lease && !lease->isNull()) {
    if (lease->isBool() || !lease->isInt() || lease->asInt() < 0) {
      throw std::runtime_error(
          "OpenBao auth response 'auth.lease_duration' must be a non-negative "
          "int.");
    }
    result.lease_duration = seconds{lease->asInt()};
  }
  if (const Json::Value* renewable = get_or_null(*auth, "renewable");
      renewable && !renewable->isNull()) {
    if (!renewable->isBool()) {
      throw std::runtime_error(
          "OpenBao auth response 'auth.renewable' must be a boolean.");
    }
    result.renewable = renewable->asBool();
  }
  return result;
}

} // namespace howling::security
