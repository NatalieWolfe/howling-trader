#include "services/grpc_shutdown.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <exception>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>

#include "grpcpp/generic/callback_generic_service.h"
#include "grpcpp/grpcpp.h"
#include "logs/testing/log_capture.h"
#include "signaling/cancellation.h"
#include "signaling/signal_handler.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::testing::Contains;
using ::testing::HasSubstr;

constexpr std::chrono::seconds TEST_WAIT_TIMEOUT{3};
constexpr std::chrono::milliseconds FAST_POLL_INTERVAL{10};

class signal_reset_guard {
public:
  signal_reset_guard() { signal_handler::instance().reset_signal(); }
  ~signal_reset_guard() { signal_handler::instance().reset_signal(); }

  signal_reset_guard(const signal_reset_guard&) = delete;
  signal_reset_guard& operator=(const signal_reset_guard&) = delete;
};

struct server_guard {
  std::unique_ptr<grpc::CallbackGenericService> service;
  std::unique_ptr<grpc::Server> server;
  int port = 0;

  ~server_guard() {
    if (server) server->Shutdown();
  }
};

server_guard start_test_server() {
  std::unique_ptr<grpc::CallbackGenericService> service =
      std::make_unique<grpc::CallbackGenericService>();
  grpc::ServerBuilder builder;
  int selected_port = 0;
  builder.AddListeningPort(
      "127.0.0.1:0", grpc::InsecureServerCredentials(), &selected_port);
  builder.RegisterCallbackGenericService(service.get());
  std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
  return server_guard{
      .service = std::move(service),
      .server = std::move(server),
      .port = selected_port,
  };
}

class async_shutdown_wait {
public:
  async_shutdown_wait(
      grpc::Server& server,
      const cancellation& cancel,
      grpc_shutdown_options options)
      : _server(server) {
    _future = _promise.get_future();
    _thread = std::thread([this, &cancel, options = std::move(options)]() {
      _started.store(true, std::memory_order_release);
      try {
        wait_for_grpc_shutdown(_server, cancel, options);
        _promise.set_value();
      } catch (...) { _promise.set_exception(std::current_exception()); }
    });
  }

  ~async_shutdown_wait() {
    if (_thread.joinable()) {
      _server.Shutdown();
      _thread.join();
    }
  }

  async_shutdown_wait(const async_shutdown_wait&) = delete;
  async_shutdown_wait& operator=(const async_shutdown_wait&) = delete;

  void wait_until_started() const {
    while (!_started.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  std::future_status wait_for(std::chrono::milliseconds timeout) {
    return _future.wait_for(timeout);
  }

  void get() { _future.get(); }

private:
  grpc::Server& _server;
  std::atomic<bool> _started{false};
  std::promise<void> _promise;
  std::future<void> _future;
  std::thread _thread;
};

class GrpcShutdownTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!signal_handler::is_initialized()) signal_handler::initialize();
  }

  void SetUp() override { signal_handler::instance().reset_signal(); }

  void TearDown() override { signal_handler::instance().reset_signal(); }

  signal_reset_guard _signal_guard;
};

TEST_F(GrpcShutdownTest, RejectsInvalidOptions) {
  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  std::atomic<int> on_shutdown_count{0};

  EXPECT_THROW(
      wait_for_grpc_shutdown(
          *guard.server,
          cancel,
          {.poll_interval = std::chrono::milliseconds(0),
           .on_shutdown = [&on_shutdown_count]() { ++on_shutdown_count; }}),
      std::invalid_argument);

  EXPECT_THROW(
      wait_for_grpc_shutdown(
          *guard.server,
          cancel,
          {.poll_interval = std::chrono::milliseconds(-10),
           .on_shutdown = [&on_shutdown_count]() { ++on_shutdown_count; }}),
      std::invalid_argument);

  EXPECT_THROW(
      wait_for_grpc_shutdown(
          *guard.server,
          cancel,
          {.grace_period = std::chrono::milliseconds(-1),
           .on_shutdown = [&on_shutdown_count]() { ++on_shutdown_count; }}),
      std::invalid_argument);

  EXPECT_EQ(on_shutdown_count.load(), 0);
}

TEST_F(GrpcShutdownTest, ExitsOnSigterm) {
  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  std::atomic<int> on_shutdown_count{0};
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = FAST_POLL_INTERVAL,
       .on_shutdown = [&on_shutdown_count]() {
         on_shutdown_count.fetch_add(1, std::memory_order_relaxed);
       }});
  wait.wait_until_started();

  ASSERT_EQ(std::raise(SIGTERM), 0);
  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_EQ(on_shutdown_count.load(std::memory_order_relaxed), 1);
  EXPECT_EQ(cancel.received_signal(), SIGTERM);
}

TEST_F(GrpcShutdownTest, ExitsOnSigint) {
  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  std::atomic<int> on_shutdown_count{0};
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = FAST_POLL_INTERVAL,
       .on_shutdown = [&on_shutdown_count]() {
         on_shutdown_count.fetch_add(1, std::memory_order_relaxed);
       }});
  wait.wait_until_started();

  ASSERT_EQ(std::raise(SIGINT), 0);
  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_EQ(on_shutdown_count.load(std::memory_order_relaxed), 1);
  EXPECT_EQ(cancel.received_signal(), SIGINT);
}

TEST_F(GrpcShutdownTest, ExitsImmediatelyWhenSignalAlreadyReceived) {
  ASSERT_EQ(std::raise(SIGTERM), 0);

  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  ASSERT_TRUE(cancel.is_cancelled());
  ASSERT_EQ(cancel.received_signal(), SIGTERM);

  std::atomic<int> on_shutdown_count{0};
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = std::chrono::seconds(5),
       .on_shutdown = [&on_shutdown_count]() {
         on_shutdown_count.fetch_add(1, std::memory_order_relaxed);
       }});

  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_EQ(on_shutdown_count.load(std::memory_order_relaxed), 1);
}

TEST_F(GrpcShutdownTest, ExitsOnProgrammaticCancel) {
  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  std::atomic<int> on_shutdown_count{0};
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = std::chrono::seconds(5),
       .on_shutdown = [&on_shutdown_count]() {
         on_shutdown_count.fetch_add(1, std::memory_order_relaxed);
       }});
  wait.wait_until_started();

  cancel.cancel();
  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_EQ(on_shutdown_count.load(std::memory_order_relaxed), 1);
}

TEST_F(GrpcShutdownTest, ExitsCleanlyWhenServerShutDownExternally) {
  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  std::atomic<int> on_shutdown_count{0};
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = std::chrono::seconds(5),
       .on_shutdown = [&on_shutdown_count]() {
         on_shutdown_count.fetch_add(1, std::memory_order_relaxed);
       }});
  wait.wait_until_started();

  guard.server->Shutdown();
  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_EQ(on_shutdown_count.load(std::memory_order_relaxed), 1);
  EXPECT_FALSE(cancel.is_cancelled());
}

TEST_F(GrpcShutdownTest, LogsAndContinuesWhenOnShutdownThrows) {
  testing::log_capture capture;

  server_guard guard = start_test_server();
  ASSERT_NE(guard.server, nullptr);
  ASSERT_GT(guard.port, 0);

  cancellation cancel;
  async_shutdown_wait wait(
      *guard.server,
      cancel,
      {.poll_interval = FAST_POLL_INTERVAL,
       .on_shutdown = []() { throw std::runtime_error("on_shutdown boom"); }});
  wait.wait_until_started();

  cancel.cancel();
  ASSERT_EQ(wait.wait_for(TEST_WAIT_TIMEOUT), std::future_status::ready);
  EXPECT_NO_THROW(wait.get());
  EXPECT_THAT(capture.errors(), Contains(HasSubstr("on_shutdown boom")));
}

} // namespace
} // namespace howling
