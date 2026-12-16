#include "services/security/bao_server_fake.h"

#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/strings/str_cat.h"
#include "boost/asio.hpp"
#include "boost/asio/buffer.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast.hpp"
#include "net/test_tls_cert.h"
#include "strings/json.h"
#include "json/value.h"

ABSL_DECLARE_FLAG(std::string, bao_address);

namespace howling::security {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;
namespace ssl = ::boost::asio::ssl;

http::response<http::string_body> make_auth_response(
    unsigned int version,
    const std::string& token,
    std::chrono::seconds lease_duration,
    bool renewable) {
  http::response<http::string_body> res{http::status::ok, version};
  res.set(http::field::content_type, "application/json");
  Json::Value body(Json::objectValue);
  Json::Value auth(Json::objectValue);
  auth["client_token"] = token;
  auth["lease_duration"] = static_cast<Json::Int64>(lease_duration.count());
  auth["renewable"] = renewable;
  body["auth"] = auth;
  res.body() = howling::to_string(body);
  return res;
}

http::response<http::string_body> make_error_response(
    unsigned int version, http::status status, const std::string& message) {
  http::response<http::string_body> res{status, version};
  res.set(http::field::content_type, "application/json");
  Json::Value body(Json::objectValue);
  Json::Value errors(Json::arrayValue);
  errors.append(message);
  body["errors"] = errors;
  res.body() = howling::to_string(body);
  return res;
}

template <typename State>
http::response<http::string_body> build_response(
    const http::request<http::string_body>& req,
    std::mutex& state_mutex,
    State& state) {
  std::lock_guard<std::mutex> lock(state_mutex);
  state.last_request_body = req.body();
  state.last_request_target = std::string(req.target());
  state.last_auth_token = std::string(req["X-Vault-Token"]);

  http::response<http::string_body> res{http::status::ok, req.version()};
  res.set(http::field::content_type, "application/json");

  if (req.target() == "/v1/sys/health") {
    res.body() = R"json({"initialized": true, "sealed": false})json";
    return res;
  }

  if (req.target() == "/v1/auth/approle/login") {
    ++state.login_count;
    if (state.login_error_count > 0) {
      --state.login_error_count;
      return make_error_response(
          req.version(),
          static_cast<http::status>(state.login_error_status),
          "simulated login error");
    }

    if (!state.login_response_override.empty()) {
      res.body() = state.login_response_override;
      return res;
    }

    Json::Value req_json;
    try {
      req_json = to_json(req.body());
    } catch (...) {
      return make_error_response(
          req.version(), http::status::bad_request, "invalid json");
    }
    if (!req_json.isObject()) {
      return make_error_response(
          req.version(), http::status::bad_request, "expected json object");
    }
    const Json::Value* role_id_val = req_json.find("role_id");
    const Json::Value* secret_id_val = req_json.find("secret_id");
    const std::string role_id =
        role_id_val && role_id_val->isString() ? role_id_val->asString() : "";
    const std::string secret_id = secret_id_val && secret_id_val->isString()
        ? secret_id_val->asString()
        : "";
    if (role_id.empty() || secret_id.empty()) {
      return make_error_response(
          req.version(),
          http::status::bad_request,
          "missing role_id or secret_id");
    }
    if (state.has_expected_credentials &&
        (role_id != state.expected_role_id ||
         secret_id != state.expected_secret_id)) {
      return make_error_response(
          req.version(),
          http::status::forbidden,
          "invalid role_id or secret_id");
    }

    state.active_token = state.login_count == 1
        ? std::string(bao_server_fake::CLIENT_TOKEN)
        : absl::StrCat(bao_server_fake::CLIENT_TOKEN, "_", state.login_count);
    return make_auth_response(
        req.version(),
        state.active_token,
        state.lease_duration,
        state.renewable);
  }

  if (req.target() == "/v1/auth/token/renew-self") {
    ++state.renew_count;
    const std::string_view token = req["X-Vault-Token"];
    if (state.active_token.empty() || token != state.active_token) {
      return make_error_response(
          req.version(), http::status::forbidden, "permission denied");
    }
    if (state.renew_forbidden_count > 0) {
      --state.renew_forbidden_count;
      return make_error_response(
          req.version(), http::status::forbidden, "token cannot be renewed");
    }
    if (state.renew_error_count > 0) {
      --state.renew_error_count;
      return make_error_response(
          req.version(),
          static_cast<http::status>(state.renew_error_status),
          "simulated renew error");
    }

    bool renewable = state.renewable;
    std::chrono::seconds lease_duration = state.lease_duration;
    if (state.renew_non_renewable_count > 0) {
      --state.renew_non_renewable_count;
      renewable = false;
      lease_duration = std::chrono::seconds{0};
    }
    return make_auth_response(
        req.version(), state.active_token, lease_duration, renewable);
  }

  ++state.api_request_count;
  if (state.api_forbidden_count > 0) {
    --state.api_forbidden_count;
    return make_error_response(
        req.version(), http::status::forbidden, "permission denied");
  }
  if (state.require_valid_token &&
      (state.active_token.empty() ||
       req["X-Vault-Token"] != state.active_token)) {
    return make_error_response(
        req.version(), http::status::forbidden, "permission denied");
  }

  if (req.target().starts_with("/v1/secret/data/")) {
    if (state.secret_not_found_count > 0) {
      --state.secret_not_found_count;
      res.result(http::status::not_found);
      res.body() = R"json({"errors":[]})json";
    } else {
      res.body() = R"json({"data":{"data":{"key":"value"}}})json";
    }
  } else if (req.target().starts_with("/v1/pki/issue/")) {
    res.body() = R"json({
      "data": {
        "certificate": "test_cert",
        "private_key": "test_key",
        "ca_chain": ["ca1", "ca2"]
      }
    })json";
  } else if (req.target() == "/v1/pki/ca/pem") {
    res.body() = "test_ca_cert";
  } else if (req.target().starts_with("/v1/transit/encrypt/")) {
    res.body() =
        R"json({"data":{"ciphertext":"vault:v1:test_ciphertext"}})json";
  } else if (req.target().starts_with("/v1/transit/decrypt/")) {
    // "test_plaintext" in base64.
    res.body() = R"json({"data":{"plaintext":"dGVzdF9wbGFpbnRleHQ="}})json";
  } else {
    res.body() = absl::StrCat(
        "{\"auth\": {\"client_token\": \"",
        bao_server_fake::CLIENT_TOKEN,
        "\"}}");
  }
  return res;
}

template <typename Stream, typename State>
void handle_request(Stream& stream, std::mutex& state_mutex, State& state) {
  beast::flat_buffer buffer;
  http::request<http::string_body> req;
  beast::error_code ec;
  http::read(stream, buffer, req, ec);
  if (ec) return;

  http::response<http::string_body> res =
      build_response(req, state_mutex, state);
  res.prepare_payload();
  http::write(stream, res, ec);
  if (ec) return;

  if constexpr (std::is_same_v<Stream, ssl::stream<beast::tcp_stream>>) {
    stream.shutdown(ec);
  } else {
    stream.socket().shutdown(asio::ip::tcp::socket::shutdown_both, ec);
  }
}

} // namespace

bao_server_fake::bao_server_fake(bool configure_flags, bool use_ssl)
    : _acceptor(_ioc, {asio::ip::make_address("127.0.0.1"), 0}),
      _ssl_ctx(ssl::context::tlsv12_server), _use_ssl(use_ssl) {
  _port = _acceptor.local_endpoint().port();
  if (_use_ssl) {
    net::testing::self_signed_cert cert = net::testing::make_self_signed_cert();
    _ca_cert_pem = cert.cert_pem;
    _ssl_ctx.use_certificate_chain(asio::buffer(cert.cert_pem));
    _ssl_ctx.use_private_key(asio::buffer(cert.key_pem), ssl::context::pem);
  }

  if (configure_flags) {
    absl::SetFlag(
        &FLAGS_bao_address,
        absl::StrCat(_use_ssl ? "https" : "http", "://127.0.0.1:", _port));
  }
}

bao_server_fake::~bao_server_fake() {
  _stopped.store(true);
  beast::error_code ec;
  _acceptor.cancel(ec);
  _acceptor.close(ec);
  asio::ip::tcp::socket wake_socket(_ioc);
  wake_socket.connect({asio::ip::make_address("127.0.0.1"), _port}, ec);
  if (_server_thread.joinable()) _server_thread.join();
}

void bao_server_fake::start() {
  _server_thread = std::thread([this]() {
    try {
      while (!_stopped.load()) {
        beast::error_code ec;
        asio::ip::tcp::socket socket(_ioc);
        _acceptor.accept(socket, ec);
        if (ec || _stopped.load()) return;

        if (_use_ssl) {
          ssl::stream<beast::tcp_stream> stream(std::move(socket), _ssl_ctx);
          stream.handshake(ssl::stream_base::server, ec);
          if (ec) continue;
          handle_request(stream, _state_mutex, _state);
        } else {
          beast::tcp_stream stream(std::move(socket));
          handle_request(stream, _state_mutex, _state);
        }
      }
    } catch (...) {}
  });
}

void bao_server_fake::set_secret_not_found_count(int count) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.secret_not_found_count = count;
}

void bao_server_fake::set_approle_credentials(
    std::string role_id, std::string secret_id) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.has_expected_credentials = true;
  _state.expected_role_id = std::move(role_id);
  _state.expected_secret_id = std::move(secret_id);
}

void bao_server_fake::set_lease_duration(std::chrono::seconds duration) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.lease_duration = duration;
}

void bao_server_fake::set_renewable(bool renewable) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.renewable = renewable;
}

void bao_server_fake::set_login_error_count(int count, int status_code) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.login_error_count = count;
  _state.login_error_status = status_code;
}

void bao_server_fake::set_renew_forbidden_count(int count) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.renew_forbidden_count = count;
}

void bao_server_fake::set_renew_non_renewable_count(int count) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.renew_non_renewable_count = count;
}

void bao_server_fake::set_renew_error_count(int count, int status_code) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.renew_error_count = count;
  _state.renew_error_status = status_code;
}

void bao_server_fake::set_api_forbidden_count(int count) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.api_forbidden_count = count;
}

void bao_server_fake::set_require_valid_token(bool require) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.require_valid_token = require;
}

void bao_server_fake::invalidate_token() {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.active_token.clear();
}

void bao_server_fake::set_login_response_override(std::string body) {
  std::lock_guard<std::mutex> lock(_state_mutex);
  _state.login_response_override = std::move(body);
}

int bao_server_fake::login_count() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.login_count;
}

int bao_server_fake::renew_count() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.renew_count;
}

int bao_server_fake::api_request_count() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.api_request_count;
}

std::string bao_server_fake::last_auth_token() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.last_auth_token;
}

std::string bao_server_fake::last_request_target() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.last_request_target;
}

std::string bao_server_fake::last_request_body() const {
  std::lock_guard<std::mutex> lock(_state_mutex);
  return _state.last_request_body;
}

} // namespace howling::security
