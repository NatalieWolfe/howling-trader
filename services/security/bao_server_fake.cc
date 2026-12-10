#include "services/security/bao_server_fake.h"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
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

constexpr std::string_view SECRET_DATA_PREFIX = "/v1/secret/data/";

struct request_state {
  std::string* last_request_body;
  int* secret_not_found_count;
  const std::unordered_map<std::string, Json::Value>& secrets;
  const std::optional<net::testing::self_signed_cert>& pki_cert;
};

std::string build_secret_response_body(
    std::string_view target,
    const std::unordered_map<std::string, Json::Value>& secrets) {
  std::string_view secret_path = target.substr(SECRET_DATA_PREFIX.size());
  if (std::size_t query_pos = secret_path.find('?');
      query_pos != std::string_view::npos) {
    secret_path = secret_path.substr(0, query_pos);
  }
  auto itr = secrets.find(std::string{secret_path});
  if (itr == secrets.end()) {
    return R"json({"data":{"data":{"key":"value"}}})json";
  }
  Json::Value response;
  response["data"]["data"] = itr->second;
  return to_string(response);
}

std::string build_pki_issue_response_body(
    const std::optional<net::testing::self_signed_cert>& pki_cert) {
  if (!pki_cert.has_value()) {
    return R"json({
      "data": {
        "certificate": "test_cert",
        "private_key": "test_key",
        "ca_chain": ["ca1", "ca2"]
      }
    })json";
  }
  Json::Value response;
  response["data"]["certificate"] = pki_cert->cert_pem;
  response["data"]["private_key"] = pki_cert->key_pem;
  Json::Value ca_chain{Json::arrayValue};
  ca_chain.append(pki_cert->cert_pem);
  response["data"]["ca_chain"] = ca_chain;
  return to_string(response);
}

template <typename Stream>
void handle_request(Stream& stream, const request_state& state) {
  beast::flat_buffer buffer;
  http::request<http::string_body> req;
  beast::error_code ec;
  http::read(stream, buffer, req, ec);
  if (ec) return;

  *state.last_request_body = req.body();

  http::response<http::string_body> res{http::status::ok, req.version()};
  res.set(http::field::content_type, "application/json");

  if (req.target() == "/v1/sys/health") {
    res.body() = "{\"initialized\": true, \"sealed\": false}";
  } else if (req.target().starts_with(SECRET_DATA_PREFIX)) {
    if (*state.secret_not_found_count > 0) {
      --(*state.secret_not_found_count);
      res.result(http::status::not_found);
      res.body() = R"json({"errors":[]})json";
    } else {
      res.body() = build_secret_response_body(
          std::string_view{req.target().data(), req.target().size()},
          state.secrets);
    }
  } else if (req.target().starts_with("/v1/pki/issue/")) {
    res.body() = build_pki_issue_response_body(state.pki_cert);
  } else if (req.target() == "/v1/pki/ca/pem") {
    res.body() = "test_ca_cert";
  } else if (req.target().starts_with("/v1/transit/encrypt/")) {
    res.body() =
        R"json({"data":{"ciphertext":"vault:v1:test_ciphertext"}})json";
  } else if (req.target().starts_with("/v1/transit/decrypt/")) {
    // "test_plaintext" in base64
    res.body() = R"json({"data":{"plaintext":"dGVzdF9wbGFpbnRleHQ="}})json";
  } else {
    res.body() = absl::StrCat(
        "{\"auth\": {\"client_token\": \"",
        bao_server_fake::CLIENT_TOKEN,
        "\"}}");
  }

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

void bao_server_fake::set_secret(
    std::string_view path, const Json::Value& data) {
  if (_server_thread.joinable()) {
    throw std::logic_error("Cannot register secret after server has started.");
  }
  if (path.empty()) {
    throw std::invalid_argument("Secret path must not be empty.");
  }
  _secrets.insert_or_assign(std::string{path}, data);
}

void bao_server_fake::enable_valid_pki_certificates() {
  if (_server_thread.joinable()) {
    throw std::logic_error(
        "Cannot enable valid PKI certificates after server has started.");
  }
  _pki_cert = net::testing::make_self_signed_cert();
}

void bao_server_fake::start() {
  _server_thread = std::thread([this]() {
    try {
      const request_state state{
          .last_request_body = &_last_request_body,
          .secret_not_found_count = &_secret_not_found_count,
          .secrets = _secrets,
          .pki_cert = _pki_cert,
      };
      while (!_stopped.load()) {
        beast::error_code ec;
        asio::ip::tcp::socket socket(_ioc);
        _acceptor.accept(socket, ec);
        if (ec || _stopped.load()) return;

        if (_use_ssl) {
          ssl::stream<beast::tcp_stream> stream(std::move(socket), _ssl_ctx);
          stream.handshake(ssl::stream_base::server, ec);
          if (ec) continue;
          handle_request(stream, state);
        } else {
          beast::tcp_stream stream(std::move(socket));
          handle_request(stream, state);
        }
      }
    } catch (...) {}
  });
}

} // namespace howling::security
