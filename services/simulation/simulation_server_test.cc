#include "services/simulation/simulation_server.h"

#include <chrono>
#include <csignal>
#include <future>
#include <memory>
#include <thread>

#include "net/test_tls_cert.h"
#include "services/database.h"
#include "services/mock_database.h"
#include "services/mock_security.h"
#include "services/security/certificate_bundle.h"
#include "signaling/cancellation.h"
#include "signaling/signal_handler.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;
using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

constexpr seconds TEST_TIMEOUT{5};
constexpr milliseconds FAST_POLL_INTERVAL{10};

struct cancel_on_exit {
  cancellation& cancel;
  ~cancel_on_exit() { cancel.cancel(); }
};

class SimulationServerTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!signal_handler::is_initialized()) signal_handler::initialize();
  }

  void SetUp() override {
    signal_handler::instance().reset_signal();
    net::testing::self_signed_cert cert = net::testing::make_self_signed_cert();
    ON_CALL(_security, create_certificate(_, _))
        .WillByDefault(Return(
            certificate_bundle{
                .certificate = cert.cert_pem,
                .private_key = cert.key_pem,
                .ca_chain = cert.cert_pem,
            }));
  }

  void TearDown() override { signal_handler::instance().reset_signal(); }

  database_pool _db_pool{[]() -> std::unique_ptr<database> {
    return std::make_unique<NiceMock<mock_database>>();
  }};
  NiceMock<mock_security_client> _security;
};

TEST_F(SimulationServerTest, ExitsCleanlyOnSigterm) {
  std::promise<int> ready_promise;
  std::future<int> ready_future = ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_simulation_server(
        _db_pool,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port) {
           ready_promise.set_value(grpc_port);
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_GT(ready_future.get(), 0);

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

TEST_F(SimulationServerTest, ExitsCleanlyOnSigint) {
  std::promise<int> ready_promise;
  std::future<int> ready_future = ready_promise.get_future();
  std::promise<void> done_promise;
  std::future<void> done_future = done_promise.get_future();

  cancellation cancel;
  std::jthread server_thread([&]() {
    run_simulation_server(
        _db_pool,
        _security,
        cancel,
        {.grpc_address = "127.0.0.1:0",
         .shutdown_options = {.poll_interval = FAST_POLL_INTERVAL},
         .on_ready = [&](int grpc_port) {
           ready_promise.set_value(grpc_port);
         }});
    done_promise.set_value();
  });
  cancel_on_exit cancel_guard{cancel};

  ASSERT_EQ(ready_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_GT(ready_future.get(), 0);

  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_EQ(done_future.wait_for(TEST_TIMEOUT), std::future_status::ready);
  EXPECT_EQ(cancel.received_signal(), SIGINT);
}

} // namespace
} // namespace howling
