#include "services/grpc_shutdown.h"

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <thread>
#include <tuple>

#include "absl/log/log.h"
#include "grpcpp/grpcpp.h"
#include "signaling/cancellation.h"
#include "time/wait.h"

namespace howling {
namespace {

using ::std::chrono::floor;
using ::std::chrono::milliseconds;
using ::std::chrono::system_clock;

using time_point = ::std::chrono::system_clock::time_point;

time_point compute_shutdown_deadline(milliseconds grace_period) {
  const time_point now = system_clock::now();
  const system_clock::duration max_remaining = time_point::max() - now;
  if (grace_period >= floor<milliseconds>(max_remaining)) {
    return time_point::max();
  }
  return now + grace_period;
}

template <typename ShutdownFn>
class watcher_guard {
public:
  watcher_guard(
      cancellation& watcher_cancel,
      std::jthread& watcher,
      const ShutdownFn& trigger_shutdown)
      : _watcher_cancel(watcher_cancel), _watcher(watcher),
        _trigger_shutdown(trigger_shutdown) {}

  watcher_guard(const watcher_guard&) = delete;
  watcher_guard& operator=(const watcher_guard&) = delete;

  ~watcher_guard() {
    _watcher_cancel.cancel();
    if (_watcher.joinable()) _watcher.join();
    _trigger_shutdown();
  }

private:
  cancellation& _watcher_cancel;
  std::jthread& _watcher;
  const ShutdownFn& _trigger_shutdown;
};

} // namespace

void wait_for_grpc_shutdown(
    grpc::Server& server,
    const cancellation& cancel,
    const grpc_shutdown_options& options) {
  if (options.poll_interval <= milliseconds::zero()) {
    throw std::invalid_argument("options.poll_interval must be positive.");
  }
  if (options.grace_period < milliseconds::zero()) {
    throw std::invalid_argument("options.grace_period must not be negative.");
  }

  std::atomic<bool> shutdown_initiated{false};
  auto trigger_shutdown = [&]() {
    if (shutdown_initiated.exchange(true, std::memory_order_acq_rel)) return;
    if (options.on_shutdown) {
      try {
        options.on_shutdown();
      } catch (const std::exception& e) {
        LOG(ERROR) << "gRPC shutdown callback threw exception: " << e.what();
      } catch (...) {
        LOG(ERROR) << "gRPC shutdown callback threw an unknown exception.";
      }
    }
    server.Shutdown(compute_shutdown_deadline(options.grace_period));
  };

  cancellation watcher_cancel = cancellation::with_parent(cancel);
  std::jthread watcher([&]() {
    while (!watcher_cancel.is_cancelled()) {
      std::ignore = wait_for(options.poll_interval, watcher_cancel);
    }
    trigger_shutdown();
  });

  watcher_guard guard(watcher_cancel, watcher, trigger_shutdown);
  server.Wait();
}

} // namespace howling
