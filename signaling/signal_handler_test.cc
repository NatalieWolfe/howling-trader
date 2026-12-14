#include "signaling/signal_handler.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "logs/testing/log_capture.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {

struct signal_handler_test_peer {
  using registration = signal_handler::_callback_registration;

  static registration
  on_signal(const signal_handler& handler, std::function<void(int)> callback) {
    return handler._on_signal(std::move(callback));
  }
};

namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;

void ensure_initialized() {
  if (!signal_handler::is_initialized()) signal_handler::initialize();
}

class signal_reset_guard {
public:
  signal_reset_guard() { signal_handler::instance().reset_signal(); }
  ~signal_reset_guard() { signal_handler::instance().reset_signal(); }

  signal_reset_guard(const signal_reset_guard&) = delete;
  signal_reset_guard& operator=(const signal_reset_guard&) = delete;
};

TEST(SignalHandlerTest, UninitializedStateAndSingleInitialization) {
  ASSERT_FALSE(signal_handler::is_initialized());
  EXPECT_THROW(static_cast<void>(signal_handler::instance()), std::logic_error);

  signal_handler::initialize();

  EXPECT_TRUE(signal_handler::is_initialized());
  signal_handler& handler = signal_handler::instance();
  EXPECT_FALSE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), 0);

  // Initializing a second time must fail rather than overwrite state.
  EXPECT_THROW(signal_handler::initialize(), std::logic_error);
}

TEST(SignalHandlerTest, CapturesSigtermAndResets) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  ASSERT_FALSE(handler.has_received_signal());
  ASSERT_EQ(handler.received_signal(), 0);

  ASSERT_EQ(std::raise(SIGTERM), 0);
  EXPECT_TRUE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), SIGTERM);

  handler.reset_signal();
  EXPECT_FALSE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), 0);
}

TEST(SignalHandlerTest, CapturesSigintAndResets) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_TRUE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), SIGINT);

  handler.reset_signal();
  EXPECT_FALSE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), 0);
}

TEST(SignalHandlerTest, PreservesFirstReceivedSignal) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  ASSERT_EQ(std::raise(SIGTERM), 0);
  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_TRUE(handler.has_received_signal());
  EXPECT_EQ(handler.received_signal(), SIGTERM);
}

TEST(SignalHandlerTest, ConcurrentAccessAndRepeatedInitAreThreadSafe) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  constexpr int thread_count = 4;
  std::atomic<int> ready_threads{0};
  std::atomic<int> observed_sigterm_count{0};
  std::atomic<int> rejected_init_count{0};

  std::vector<std::thread> threads;
  threads.reserve(thread_count);
  for (int i = 0; i < thread_count; ++i) {
    threads.emplace_back([&]() {
      try {
        signal_handler::initialize();
      } catch (const std::logic_error&) {
        rejected_init_count.fetch_add(1, std::memory_order_relaxed);
      }

      ready_threads.fetch_add(1, std::memory_order_release);
      while (!handler.has_received_signal()) std::this_thread::yield();
      if (handler.received_signal() == SIGTERM) {
        observed_sigterm_count.fetch_add(1, std::memory_order_relaxed);
      }
    });
  }

  while (ready_threads.load(std::memory_order_acquire) < thread_count) {
    std::this_thread::yield();
  }
  ASSERT_EQ(std::raise(SIGTERM), 0);

  for (std::thread& worker : threads) worker.join();

  EXPECT_EQ(rejected_init_count.load(), thread_count);
  EXPECT_EQ(observed_sigterm_count.load(), thread_count);
}

TEST(SignalHandlerTest, OnSignalRejectsEmptyCallback) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  EXPECT_THROW(
      (void)signal_handler_test_peer::on_signal(
          handler, std::function<void(int)>{}),
      std::invalid_argument);
}

TEST(SignalHandlerTest, OnSignalDispatchesAsynchronouslyAndTracksResets) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  std::mutex mutex;
  std::condition_variable cv;
  std::vector<int> observed;
  const std::thread::id main_thread_id = std::this_thread::get_id();
  std::thread::id callback_thread_id{};

  signal_handler_test_peer::registration registration =
      signal_handler_test_peer::on_signal(handler, [&](int sig) {
        {
          std::lock_guard lock(mutex);
          observed.push_back(sig);
          callback_thread_id = std::this_thread::get_id();
        }
        cv.notify_all();
      });

  ASSERT_EQ(std::raise(SIGTERM), 0);
  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(
        lock, std::chrono::seconds(2), [&]() { return observed.size() == 1; }));
    EXPECT_EQ(observed[0], SIGTERM);
    EXPECT_NE(callback_thread_id, main_thread_id);
  }

  // A second signal before reset_signal() is ignored and does not re-fire.
  ASSERT_EQ(std::raise(SIGINT), 0);
  EXPECT_EQ(handler.received_signal(), SIGTERM);

  // After reset_signal(), the persistent registration receives the next signal.
  handler.reset_signal();
  ASSERT_EQ(std::raise(SIGINT), 0);
  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(
        lock, std::chrono::seconds(2), [&]() { return observed.size() == 2; }));
    EXPECT_EQ(observed[1], SIGINT);
  }
}

TEST(SignalHandlerTest, OnSignalInvokesSynchronouslyWhenAlreadySignalled) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  ASSERT_EQ(std::raise(SIGTERM), 0);

  std::atomic<int> call_count{0};
  int observed_signal = 0;
  signal_handler_test_peer::registration registration =
      signal_handler_test_peer::on_signal(handler, [&](int sig) {
        observed_signal = sig;
        call_count.fetch_add(1, std::memory_order_relaxed);
      });

  EXPECT_EQ(call_count.load(std::memory_order_relaxed), 1);
  EXPECT_EQ(observed_signal, SIGTERM);
  registration.unregister();
  EXPECT_EQ(call_count.load(std::memory_order_relaxed), 1);
}

TEST(
    SignalHandlerTest,
    OnSignalUnregisterPreventsInvocationAndWaitsForInFlight) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();

  std::atomic<int> unregistered_count{0};
  std::atomic<int> scoped_count{0};

  signal_handler_test_peer::registration reg1 =
      signal_handler_test_peer::on_signal(handler, [&](int) {
        unregistered_count.fetch_add(1, std::memory_order_relaxed);
      });
  reg1.unregister();

  {
    signal_handler_test_peer::registration reg2 =
        signal_handler_test_peer::on_signal(handler, [&](int) {
          scoped_count.fetch_add(1, std::memory_order_relaxed);
        });
  }

  // Register a callback that blocks until released, move its registration,
  // and verify unregister() waits until the in-flight callback exits.
  std::mutex mutex;
  std::condition_variable cv;
  bool entered_callback = false;
  bool allow_exit = false;
  std::atomic<bool> callback_finished{false};

  signal_handler_test_peer::registration blocking_reg =
      signal_handler_test_peer::on_signal(handler, [&](int) {
        {
          std::lock_guard lock(mutex);
          entered_callback = true;
        }
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&]() { return allow_exit; });
        callback_finished.store(true, std::memory_order_release);
      });
  signal_handler_test_peer::registration moved_reg = std::move(blocking_reg);

  ASSERT_EQ(std::raise(SIGTERM), 0);
  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(
        lock, std::chrono::seconds(2), [&]() { return entered_callback; }));
  }

  std::atomic<bool> unregister_returned{false};
  std::thread unregisterer([&]() {
    moved_reg.unregister();
    unregister_returned.store(true, std::memory_order_release);
  });

  // Release the callback and confirm unregister() waited for it to complete.
  {
    std::lock_guard lock(mutex);
    allow_exit = true;
  }
  cv.notify_all();
  unregisterer.join();

  EXPECT_TRUE(callback_finished.load(std::memory_order_acquire));
  EXPECT_TRUE(unregister_returned.load(std::memory_order_acquire));
  EXPECT_EQ(unregistered_count.load(std::memory_order_relaxed), 0);
  EXPECT_EQ(scoped_count.load(std::memory_order_relaxed), 0);
}

TEST(SignalHandlerTest, OnSignalLogsErrorsAndContinuesWhenCallbackThrows) {
  ensure_initialized();
  signal_reset_guard guard;
  signal_handler& handler = signal_handler::instance();
  testing::log_capture capture;

  std::mutex mutex;
  std::condition_variable cv;
  bool healthy_called = false;

  signal_handler_test_peer::registration std_err_reg =
      signal_handler_test_peer::on_signal(handler, [](int) {
        throw std::runtime_error("signal callback failed");
      });
  signal_handler_test_peer::registration unknown_err_reg =
      signal_handler_test_peer::on_signal(handler, [](int) { throw 42; });
  signal_handler_test_peer::registration healthy_reg =
      signal_handler_test_peer::on_signal(handler, [&](int) {
        {
          std::lock_guard lock(mutex);
          healthy_called = true;
        }
        cv.notify_all();
      });

  ASSERT_EQ(std::raise(SIGTERM), 0);
  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(
        lock, std::chrono::seconds(2), [&]() { return healthy_called; }));
  }
  std_err_reg.unregister();
  unknown_err_reg.unregister();
  healthy_reg.unregister();

  EXPECT_THAT(
      capture.errors(),
      ElementsAre(
          HasSubstr("Signal callback threw exception: signal callback failed"),
          HasSubstr("Signal callback threw an unknown exception.")));
}

} // namespace
} // namespace howling
