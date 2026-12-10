#include "services/security/bao_server_fake.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "boost/asio/buffer.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ip/tcp.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/beast/core/error.hpp"
#include "boost/beast/core/flat_buffer.hpp"
#include "boost/beast/core/tcp_stream.hpp"
#include "boost/beast/http.hpp"
#include "openssl/bio.h"
#include "openssl/evp.h"
#include "openssl/pem.h"
#include "openssl/ssl.h"
#include "openssl/x509.h"
#include "strings/json.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::security {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;

using ::testing::HasSubstr;

http::response<http::string_body> send_plain_request(
    unsigned short port,
    http::verb method,
    std::string_view target,
    std::string_view body = "") {
  asio::io_context io_context;
  beast::tcp_stream stream{io_context};
  stream.connect(
      asio::ip::tcp::endpoint{asio::ip::make_address("127.0.0.1"), port});

  http::request<http::string_body> request{
      method, std::string{target}, /*version=*/11};
  request.set(http::field::host, "127.0.0.1");
  if (!body.empty()) {
    request.set(http::field::content_type, "application/json");
    request.body() = std::string{body};
    request.prepare_payload();
  }
  http::write(stream, request);

  beast::flat_buffer buffer;
  http::response<http::string_body> response;
  http::read(stream, buffer, response);

  beast::error_code error_code;
  stream.socket().shutdown(asio::ip::tcp::socket::shutdown_both, error_code);
  return response;
}

TEST(BaoServerFakeTest, InitializesAndCompletesVerifiedTlsHandshake) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/true);
  ASSERT_FALSE(server.ca_cert_pem().empty());
  server.start();

  asio::io_context io_context;
  asio::ssl::context ssl_context{asio::ssl::context::tls_client};
  ssl_context.add_certificate_authority(asio::buffer(server.ca_cert_pem()));
  ssl_context.set_verify_mode(asio::ssl::verify_peer);

  asio::ssl::stream<beast::tcp_stream> stream{io_context, ssl_context};
  ASSERT_EQ(
      X509_VERIFY_PARAM_set1_ip_asc(
          SSL_get0_param(stream.native_handle()), "127.0.0.1"),
      1);
  beast::get_lowest_layer(stream).connect(
      asio::ip::tcp::endpoint{
          asio::ip::make_address("127.0.0.1"), server.port()});
  ASSERT_NO_THROW(stream.handshake(asio::ssl::stream_base::client));

  http::request<http::string_body> request{
      http::verb::get, "/v1/sys/health", /*version=*/11};
  request.set(http::field::host, "127.0.0.1");
  http::write(stream, request);

  beast::flat_buffer buffer;
  http::response<http::string_body> response;
  http::read(stream, buffer, response);
  EXPECT_EQ(response.result(), http::status::ok);
  EXPECT_THAT(response.body(), HasSubstr("\"initialized\": true"));

  beast::error_code error_code;
  stream.shutdown(error_code);
}

TEST(BaoServerFakeTest, ReturnsCustomSecretsAndUnregisteredFallback) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/false);
  Json::Value schwab_secret;
  schwab_secret["api_key"] = "test_api_key";
  schwab_secret["api_secret"] = "test_api_secret";
  server.set_secret("howling/prod/schwab", schwab_secret);

  Json::Value telegram_secret;
  telegram_secret["token"] = "test_token";
  telegram_secret["chat_id"] = "12345";
  server.set_secret("howling/prod/telegram", telegram_secret);
  server.start();

  http::response<http::string_body> schwab_res = send_plain_request(
      server.port(), http::verb::get, "/v1/secret/data/howling/prod/schwab");
  ASSERT_EQ(schwab_res.result(), http::status::ok);
  Json::Value schwab_json = to_json(schwab_res.body());
  EXPECT_EQ(schwab_json["data"]["data"]["api_key"].asString(), "test_api_key");
  EXPECT_EQ(
      schwab_json["data"]["data"]["api_secret"].asString(), "test_api_secret");

  http::response<http::string_body> telegram_res = send_plain_request(
      server.port(),
      http::verb::get,
      "/v1/secret/data/howling/prod/telegram?version=3");
  ASSERT_EQ(telegram_res.result(), http::status::ok);
  Json::Value telegram_json = to_json(telegram_res.body());
  EXPECT_EQ(telegram_json["data"]["data"]["token"].asString(), "test_token");
  EXPECT_EQ(telegram_json["data"]["data"]["chat_id"].asString(), "12345");

  http::response<http::string_body> default_res = send_plain_request(
      server.port(),
      http::verb::get,
      "/v1/secret/data/unregistered/secret?version=1");
  ASSERT_EQ(default_res.result(), http::status::ok);
  Json::Value default_json = to_json(default_res.body());
  EXPECT_EQ(default_json["data"]["data"]["key"].asString(), "value");
}

TEST(BaoServerFakeTest, CustomSecretRespectsNotFoundRetrySimulation) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/false);
  Json::Value custom_secret;
  custom_secret["token"] = "retried_token";
  server.set_secret("howling/prod/telegram", custom_secret);
  server.set_secret_not_found_count(2);
  server.start();

  http::response<http::string_body> first = send_plain_request(
      server.port(), http::verb::get, "/v1/secret/data/howling/prod/telegram");
  EXPECT_EQ(first.result(), http::status::not_found);

  http::response<http::string_body> second = send_plain_request(
      server.port(), http::verb::get, "/v1/secret/data/howling/prod/telegram");
  EXPECT_EQ(second.result(), http::status::not_found);

  http::response<http::string_body> third = send_plain_request(
      server.port(), http::verb::get, "/v1/secret/data/howling/prod/telegram");
  ASSERT_EQ(third.result(), http::status::ok);
  EXPECT_EQ(
      to_json(third.body())["data"]["data"]["token"].asString(),
      "retried_token");
}

TEST(BaoServerFakeTest, ReturnsPlaceholderPkiCredentialsByDefault) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/false);
  server.start();

  http::response<http::string_body> response = send_plain_request(
      server.port(),
      http::verb::post,
      "/v1/pki/issue/test-role",
      R"json({"common_name":"localhost"})json");
  ASSERT_EQ(response.result(), http::status::ok);

  Json::Value data = to_json(response.body())["data"];
  EXPECT_EQ(data["certificate"].asString(), "test_cert");
  EXPECT_EQ(data["private_key"].asString(), "test_key");
  ASSERT_EQ(data["ca_chain"].size(), 2U);
  EXPECT_EQ(data["ca_chain"][0].asString(), "ca1");
  EXPECT_EQ(data["ca_chain"][1].asString(), "ca2");
}

TEST(BaoServerFakeTest, ReturnsValidPemPkiCertificatesWhenEnabled) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/false);
  server.enable_valid_pki_certificates();
  server.start();

  http::response<http::string_body> response = send_plain_request(
      server.port(),
      http::verb::post,
      "/v1/pki/issue/howling-node-role",
      R"json({"common_name":"howling-oauth"})json");
  ASSERT_EQ(response.result(), http::status::ok);

  Json::Value data = to_json(response.body())["data"];
  const std::string cert_pem = data["certificate"].asString();
  const std::string key_pem = data["private_key"].asString();
  ASSERT_FALSE(cert_pem.empty());
  ASSERT_FALSE(key_pem.empty());
  ASSERT_TRUE(data["ca_chain"].isArray());
  ASSERT_EQ(data["ca_chain"].size(), 1U);
  EXPECT_EQ(data["ca_chain"][0].asString(), cert_pem);

  std::unique_ptr<BIO, decltype(&BIO_free)> cert_bio{
      BIO_new_mem_buf(cert_pem.data(), static_cast<int>(cert_pem.size())),
      &BIO_free};
  ASSERT_NE(cert_bio, nullptr);
  std::unique_ptr<X509, decltype(&X509_free)> cert{
      PEM_read_bio_X509(cert_bio.get(), nullptr, nullptr, nullptr), &X509_free};
  ASSERT_NE(cert, nullptr);

  std::unique_ptr<BIO, decltype(&BIO_free)> key_bio{
      BIO_new_mem_buf(key_pem.data(), static_cast<int>(key_pem.size())),
      &BIO_free};
  ASSERT_NE(key_bio, nullptr);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pkey{
      PEM_read_bio_PrivateKey(key_bio.get(), nullptr, nullptr, nullptr),
      &EVP_PKEY_free};
  ASSERT_NE(pkey, nullptr);

  EXPECT_EQ(X509_check_private_key(cert.get(), pkey.get()), 1);
}

TEST(BaoServerFakeTest, ValidatesSetSecretAndPreStartCalls) {
  bao_server_fake server(/*configure_flags=*/false, /*use_ssl=*/false);
  Json::Value secret;
  secret["key"] = "value";
  EXPECT_THROW(server.set_secret("", secret), std::invalid_argument);

  server.start();
  EXPECT_THROW(
      server.set_secret("howling/prod/test", secret), std::logic_error);
  EXPECT_THROW(server.enable_valid_pki_certificates(), std::logic_error);
}

} // namespace
} // namespace howling::security
