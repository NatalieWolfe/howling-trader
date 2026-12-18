#include "services/security/bao_client.h"

#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "absl/time/time.h"
#include "files/files.h"
#include "functional/retry.h"
#include "services/security/bao_server_fake.h"
#include "services/security/certificate_bundle.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

ABSL_DECLARE_FLAG(std::string, bao_token);
ABSL_DECLARE_FLAG(std::string, bao_role_id_file);
ABSL_DECLARE_FLAG(std::string, bao_secret_id_file);
ABSL_DECLARE_FLAG(absl::Duration, bao_secret_retry_timeout);

namespace howling::security {
namespace {

namespace fs = ::std::filesystem;

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::std::chrono::steady_clock;
using ::testing::HasSubstr;
using ::testing::ThrowsMessage;

class temp_approle_files {
public:
  temp_approle_files(
      std::string_view role_id_content, std::string_view secret_id_content)
      : _dir(
            fs::path(::testing::TempDir()) /
            ("bao_client_test_" +
             std::to_string(steady_clock::now().time_since_epoch().count()))) {
    fs::create_directories(_dir);
    _role_id_path = _dir / "role_id";
    _secret_id_path = _dir / "secret_id";
    files::write_file(_role_id_path, role_id_content);
    files::write_file(_secret_id_path, secret_id_content);
  }

  ~temp_approle_files() {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  std::string role_id_path() const { return _role_id_path.string(); }
  std::string secret_id_path() const { return _secret_id_path.string(); }

  void update_credentials(
      std::string_view role_id_content, std::string_view secret_id_content) {
    files::write_file(_role_id_path, role_id_content);
    files::write_file(_secret_id_path, secret_id_content);
  }

private:
  fs::path _dir;
  fs::path _role_id_path;
  fs::path _secret_id_path;
};

template <typename Predicate>
bool wait_until(Predicate predicate, milliseconds timeout) {
  const steady_clock::time_point deadline = steady_clock::now() + timeout;
  while (steady_clock::now() < deadline) {
    if (predicate()) return true;
    std::this_thread::sleep_for(milliseconds{20});
  }
  return predicate();
}

TEST(BaoClientWaitForReadyTest, Success) {
  using namespace std::chrono_literals;
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  EXPECT_NO_THROW(client.wait_for_ready(1s));
}

TEST(BaoClientWaitForReadyTest, Timeout) {
  using namespace std::chrono_literals;
  // We don't start the server, so it should timeout.
  bao_client client;
  EXPECT_THAT(
      [&] { client.wait_for_ready(200ms); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("Timed out waiting for OpenBao proxy to be ready.")));
}

TEST(BaoClientGetSecretTest, Success) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  Json::Value secret = client.get_secret("howling/prod/telegram");
  EXPECT_EQ(secret["key"].asString(), "value");
}

TEST(BaoClientGetSecretTest, RetriesOnNotFoundUntilAvailable) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_secret_not_found_count(2);
  server.start();

  bao_client client;
  Json::Value secret = client.get_secret("howling/prod/telegram");
  EXPECT_EQ(secret["key"].asString(), "value");
}

TEST(BaoClientGetSecretTest, ThrowsWhenNotFoundExceedsTimeout) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_bao_secret_retry_timeout, absl::Milliseconds(50));
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_secret_not_found_count(1000);
  server.start();

  bao_client client;
  EXPECT_THAT(
      [&] {
        [[maybe_unused]] Json::Value secret =
            client.get_secret("howling/prod/schwab");
      },
      ThrowsMessage<retry_exceeded_error>(
          HasSubstr("Failed to retrieve secret via OpenBao: 404")));
}

TEST(BaoClientEncryptTest, Success) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  std::string ciphertext = client.encrypt("test-key", "test_plaintext");
  EXPECT_EQ(ciphertext, "vault:v1:test_ciphertext");
}

TEST(BaoClientDecryptTest, Success) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  std::string plaintext =
      client.decrypt("test-key", "vault:v1:test_ciphertext");
  EXPECT_EQ(plaintext, "test_plaintext");
}

TEST(BaoClientCreateCertificateTest, Success) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  certificate_bundle bundle =
      client.create_certificate("test-role", "test.example.com");

  EXPECT_EQ(bundle.certificate, "test_cert");
  EXPECT_EQ(bundle.private_key, "test_key");
  EXPECT_EQ(bundle.ca_chain, "test_cert\nca1\nca2\n");
}

TEST(BaoClientGetCaCertificateTest, Success) {
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  std::string ca_cert = client.get_ca_certificate();
  EXPECT_EQ(ca_cert, "test_ca_cert");
}

TEST(BaoClientAppRoleTest, StaticTokenTakesPrecedenceOverAppRole) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("role-1", "secret-1");
  absl::SetFlag(&FLAGS_bao_token, "static_dev_token");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_lease_duration(seconds{1});
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  Json::Value secret = client.get_secret("howling/prod/telegram");
  EXPECT_EQ(secret["key"].asString(), "value");
  EXPECT_EQ(server.last_auth_token(), "static_dev_token");
  EXPECT_EQ(server.login_count(), 0);
  EXPECT_EQ(server.renew_count(), 0);
}

TEST(BaoClientAppRoleTest, MismatchedFlagsThrowInvalidArgument) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("role-1", "secret-1");

  {
    absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
    absl::SetFlag(&FLAGS_bao_secret_id_file, "");
    bao_client client;
    EXPECT_THROW(client.wait_for_ready(seconds{1}), std::invalid_argument);
    EXPECT_THROW(
        (void)client.get_secret("howling/prod/telegram"),
        std::invalid_argument);
  }

  {
    absl::SetFlag(&FLAGS_bao_role_id_file, "");
    absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());
    bao_client client;
    EXPECT_THROW(client.wait_for_ready(seconds{1}), std::invalid_argument);
  }
}

TEST(BaoClientAppRoleTest, MissingOrEmptyCredentialFilesThrowRuntimeError) {
  absl::FlagSaver flag_saver;
  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  {
    temp_approle_files files("   \n\t ", "secret-1");
    absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
    absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());
    bao_client client;
    EXPECT_THROW(client.wait_for_ready(seconds{1}), std::runtime_error);
  }

  {
    temp_approle_files files("role-1", "\n  ");
    absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
    absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());
    bao_client client;
    EXPECT_THROW(client.wait_for_ready(seconds{1}), std::runtime_error);
  }

  {
    temp_approle_files files("role-1", "secret-1");
    absl::SetFlag(&FLAGS_bao_role_id_file, "/non/existent/role_id");
    absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());
    bao_client client;
    EXPECT_THROW(client.wait_for_ready(seconds{1}), std::runtime_error);
  }
}

TEST(BaoClientAppRoleTest, LogsInOnWaitForReadyWithTrimmedCredentials) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("  my-role-id\n", "\tmy-secret-id \r\n");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role-id", "my-secret-id");
  server.set_require_valid_token(true);
  server.set_lease_duration(seconds{3600});
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  EXPECT_EQ(server.login_count(), 1);

  Json::Value secret = client.get_secret("howling/prod/telegram");
  EXPECT_EQ(secret["key"].asString(), "value");
  EXPECT_EQ(server.last_auth_token(), bao_server_fake::CLIENT_TOKEN);
}

TEST(BaoClientAppRoleTest, WaitForReadyFailsFastOn403BadCredentials) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("wrong-role", "wrong-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("expected-role", "expected-secret");
  server.start();

  bao_client client;
  const steady_clock::time_point start = steady_clock::now();
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{5}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("403")));
  EXPECT_LT(steady_clock::now() - start, milliseconds{1000});
  EXPECT_EQ(server.login_count(), 1);
}

TEST(BaoClientAppRoleTest, WaitForReadyRetries5xxLoginErrors) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_login_error_count(2, 500);
  server.start();

  bao_client client;
  EXPECT_NO_THROW(client.wait_for_ready(seconds{3}));
  EXPECT_EQ(server.login_count(), 3);
}

TEST(BaoClientAppRoleTest, LazyLoginOnDirectApiCall) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  EXPECT_EQ(client.encrypt("k", "plain"), "vault:v1:test_ciphertext");
  EXPECT_EQ(server.login_count(), 1);
  EXPECT_EQ(server.last_auth_token(), bao_server_fake::CLIENT_TOKEN);
}

TEST(
    BaoClientAppRoleTest, BackgroundRenewalRenewsAndWakesImmediatelyOnDestroy) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_require_valid_token(true);
  server.start();

  steady_clock::time_point destroy_start;
  {
    bao_client client;
    client.wait_for_ready(seconds{2});
    EXPECT_EQ(server.login_count(), 1);
    EXPECT_TRUE(
        wait_until([&]() { return server.renew_count() >= 1; }, seconds{3}));
    EXPECT_EQ(server.login_count(), 1);
    destroy_start = steady_clock::now();
  }
  EXPECT_LT(steady_clock::now() - destroy_start, milliseconds{300});
}

TEST(BaoClientAppRoleTest, RenewalReauthenticatesWhenNonRenewable) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_renew_non_renewable_count(1);
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  ASSERT_TRUE(
      wait_until([&]() { return server.login_count() >= 2; }, seconds{3}));
  EXPECT_GE(server.renew_count(), 1);

  Json::Value secret = client.get_secret("howling/prod/telegram");
  EXPECT_EQ(secret["key"].asString(), "value");
  EXPECT_EQ(server.last_auth_token(), "test_client_token_2");
}

TEST(BaoClientAppRoleTest, RenewalReauthenticatesOn403) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_renew_forbidden_count(1);
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  ASSERT_TRUE(
      wait_until([&]() { return server.login_count() >= 2; }, seconds{3}));
  EXPECT_GE(server.renew_count(), 1);

  EXPECT_EQ(client.get_ca_certificate(), "test_ca_cert");
  EXPECT_EQ(server.last_auth_token(), "test_client_token_2");
}

TEST(BaoClientAppRoleTest, RenewalRetriesTransient5xxError) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{2});
  server.set_renew_error_count(1, 500);
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  ASSERT_TRUE(
      wait_until([&]() { return server.renew_count() >= 2; }, seconds{5}));
  EXPECT_EQ(server.login_count(), 1);
  EXPECT_EQ(client.get_ca_certificate(), "test_ca_cert");
}

TEST(BaoClientAppRoleTest, ApiCallsReauthenticateAndRetryOnceOn403) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  EXPECT_EQ(server.login_count(), 1);

  server.invalidate_token();
  EXPECT_EQ(
      client.get_secret("howling/prod/telegram")["key"].asString(), "value");
  EXPECT_EQ(server.login_count(), 2);

  server.invalidate_token();
  EXPECT_EQ(client.encrypt("k", "plain"), "vault:v1:test_ciphertext");
  EXPECT_EQ(server.login_count(), 3);

  server.invalidate_token();
  EXPECT_EQ(client.decrypt("k", "vault:v1:test_ciphertext"), "test_plaintext");
  EXPECT_EQ(server.login_count(), 4);

  server.invalidate_token();
  certificate_bundle bundle = client.create_certificate("role", "host.local");
  EXPECT_EQ(bundle.certificate, "test_cert");
  EXPECT_EQ(server.login_count(), 5);

  server.invalidate_token();
  EXPECT_EQ(client.get_ca_certificate(), "test_ca_cert");
  EXPECT_EQ(server.login_count(), 6);

  // If retry also returns 403, the client throws without looping forever.
  server.set_api_forbidden_count(2);
  EXPECT_THAT(
      [&] { (void)client.get_ca_certificate(); },
      ThrowsMessage<std::runtime_error>(HasSubstr("403")));
  EXPECT_EQ(server.login_count(), 7);
}

TEST(BaoClientAppRoleTest, ConcurrentCallersAreSynchronized) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  std::vector<std::thread> threads;
  for (int i = 0; i < 8; ++i) {
    threads.emplace_back([&]() {
      EXPECT_EQ(
          client.get_secret("howling/prod/telegram")["key"].asString(),
          "value");
      EXPECT_EQ(client.encrypt("k", "plain"), "vault:v1:test_ciphertext");
    });
  }
  for (std::thread& thread : threads) thread.join();
  EXPECT_EQ(server.login_count(), 1);
}

TEST(BaoClientAppRoleTest, StaticTokenTakesPrecedenceOverSingleAppRoleFlag) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("role-1", "secret-1");
  absl::SetFlag(&FLAGS_bao_token, "static_dev_token");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, "");

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;
  EXPECT_NO_THROW(client.wait_for_ready(seconds{2}));
  EXPECT_EQ(
      client.get_secret("howling/prod/telegram")["key"].asString(), "value");
  EXPECT_EQ(server.last_auth_token(), "static_dev_token");
  EXPECT_EQ(server.login_count(), 0);
}

TEST(BaoClientAppRoleTest, FourOhThreeRecoveryRereadsRotatedAppRoleFiles) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("role-v1", "secret-v1");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("role-v1", "secret-v1");
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  EXPECT_EQ(server.login_count(), 1);

  // Rotate credentials on disk and on the server, then invalidate the active
  // token to simulate server restart or token revocation.
  files.update_credentials("role-v2\n", "secret-v2\n");
  server.set_approle_credentials("role-v2", "secret-v2");
  server.invalidate_token();

  EXPECT_EQ(
      client.get_secret("howling/prod/telegram")["key"].asString(), "value");
  EXPECT_EQ(server.login_count(), 2);
  EXPECT_EQ(server.last_auth_token(), "test_client_token_2");
}

TEST(BaoClientAppRoleTest, RenewalReauthenticatesWhenLeaseDurationIsZero) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_renewable(true);
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  EXPECT_EQ(server.login_count(), 1);

  // Subsequent renew-self returns renewable=true with lease_duration=0.
  server.set_lease_duration(seconds{0});
  ASSERT_TRUE(
      wait_until([&]() { return server.login_count() >= 2; }, seconds{3}));
  server.set_lease_duration(seconds{60});
  EXPECT_GE(server.renew_count(), 1);
  EXPECT_EQ(client.get_ca_certificate(), "test_ca_cert");
}

TEST(
    BaoClientAppRoleTest,
    RenewalReauthenticatesWhenRenewableFalsePositiveLease) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_renewable(true);
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  client.wait_for_ready(seconds{2});
  EXPECT_EQ(server.login_count(), 1);

  // Subsequent renew-self returns renewable=false with positive lease_duration.
  server.set_renewable(false);
  ASSERT_TRUE(
      wait_until([&]() { return server.login_count() >= 2; }, seconds{3}));
  server.set_renewable(true);
  EXPECT_GE(server.renew_count(), 1);
  EXPECT_EQ(client.get_ca_certificate(), "test_ca_cert");
}

TEST(
    BaoClientAppRoleTest,
    ConcurrentLazyLoginAndRenewalWithInvalidationAreSynchronized) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.set_approle_credentials("my-role", "my-secret");
  server.set_lease_duration(seconds{1});
  server.set_require_valid_token(true);
  server.start();

  bao_client client;
  std::vector<std::thread> threads;
  for (int i = 0; i < 8; ++i) {
    threads.emplace_back([&, i]() {
      for (int iter = 0; iter < 5; ++iter) {
        if (i == 0 && iter == 2) server.invalidate_token();
        EXPECT_EQ(
            client.get_secret("howling/prod/telegram")["key"].asString(),
            "value");
        EXPECT_EQ(client.encrypt("k", "plain"), "vault:v1:test_ciphertext");
        std::this_thread::sleep_for(milliseconds{150});
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  EXPECT_GE(server.login_count(), 2);
}

TEST(BaoClientAppRoleTest, MalformedAuthResponseFieldsThrowRuntimeError) {
  absl::FlagSaver flag_saver;
  temp_approle_files files("my-role", "my-secret");
  absl::SetFlag(&FLAGS_bao_role_id_file, files.role_id_path());
  absl::SetFlag(&FLAGS_bao_secret_id_file, files.secret_id_path());

  bao_server_fake server(/*configure_flags=*/true, /*use_ssl=*/false);
  server.start();

  bao_client client;

  server.set_login_response_override(
      R"json({"auth":{"client_token":"tok","lease_duration":9999999999999,"renewable":true}})json");
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{1}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("lease_duration")));

  server.set_login_response_override(
      R"json({"auth":{"client_token":"tok","lease_duration":-1,"renewable":true}})json");
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{1}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("lease_duration")));

  server.set_login_response_override(
      R"json({"auth":{"client_token":"tok","lease_duration":true,"renewable":true}})json");
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{1}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("lease_duration")));

  server.set_login_response_override(
      R"json({"auth":{"client_token":"tok","lease_duration":60,"renewable":"yes"}})json");
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{1}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("renewable")));

  server.set_login_response_override(
      R"json({"auth":{"client_token":123,"lease_duration":60,"renewable":true}})json");
  EXPECT_THAT(
      [&] { client.wait_for_ready(seconds{1}); },
      ThrowsMessage<std::runtime_error>(HasSubstr("client_token")));
}

} // namespace
} // namespace howling::security
