#include "signaling/signal_handler.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <exception>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "absl/log/log.h"

namespace howling {

struct signal_handler::_callback_entry {
  std::mutex mutex;
  std::condition_variable cv;
  std::function<void(int)> callback;
  bool active = true;
  std::optional<std::thread::id> executing_thread_id;
  uint32_t last_notified_generation = 0;
};

namespace {

static_assert(
    std::atomic<uint64_t>::is_always_lock_free,
    "std::atomic<uint64_t> must be lock-free for async-signal-safe handling.");
static_assert(
    std::atomic<int>::is_always_lock_free,
    "std::atomic<int> must be lock-free for async-signal-safe handling.");

constexpr unsigned char STOP_DISPATCH_LOOP = 0;
constexpr unsigned char NOTIFY_CALLBACKS = 1;
constexpr int INFINITE_POLL_TIMEOUT = -1;

// Outcome of draining all currently queued command bytes from the self-pipe.
struct pipe_events {
  bool stop = false;
  bool signal = false;
};

// Upper 32 bits: monotonic signal generation counter.
// Lower 32 bits: active signal number (0 when no signal is pending).
std::atomic<uint64_t> signal_state{0};
std::atomic<int> signal_pipe_write_fd{-1};
std::mutex initialization_mutex;
std::atomic<signal_handler*> active_instance{nullptr};

std::mutex callbacks_mutex;

// Extracts the active POSIX signal number from packed signal_state.
constexpr int unpack_signal(uint64_t state) noexcept {
  return static_cast<int>(state & 0xFFFFFFFFULL);
}

// Extracts the monotonic signal capture generation from packed signal_state.
constexpr uint32_t unpack_generation(uint64_t state) noexcept {
  return static_cast<uint32_t>(state >> 32);
}

// Packs a capture generation and signal number into one lock-free uint64_t.
constexpr uint64_t pack_state(uint32_t generation, int signal_number) noexcept {
  return (static_cast<uint64_t>(generation) << 32) |
      static_cast<uint32_t>(signal_number);
}

} // namespace

class signal_handler::_signal_dispatcher {
public:
  _signal_dispatcher(int read_fd, int write_fd)
      : _read_fd(read_fd), _write_fd(write_fd),
        _thread(&_signal_dispatcher::_dispatch_loop, this) {}

  _signal_dispatcher(const _signal_dispatcher&) = delete;
  _signal_dispatcher& operator=(const _signal_dispatcher&) = delete;

  ~_signal_dispatcher() {
    signal_pipe_write_fd.store(-1, std::memory_order_release);
    struct sigaction default_action{};
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);
    default_action.sa_flags = 0;
    sigaction(SIGINT, &default_action, /*oldact=*/nullptr);
    sigaction(SIGTERM, &default_action, /*oldact=*/nullptr);

    _stopping.store(true, std::memory_order_release);
    if (_write_fd >= 0) {
      const ssize_t written =
          ::write(_write_fd, &STOP_DISPATCH_LOOP, sizeof(STOP_DISPATCH_LOOP));
      (void)written;
    }
    if (_thread.joinable()) _thread.join();

    if (_read_fd >= 0) ::close(_read_fd);
    if (_write_fd >= 0) ::close(_write_fd);
  }

  // Returns the process-wide registry of weak pointers to active callbacks.
  static std::vector<std::weak_ptr<_callback_entry>>& callbacks() {
    static std::vector<std::weak_ptr<_callback_entry>> registry;
    return registry;
  }

  // Invokes a single callback entry at most once per capture generation.
  static void invoke_callback_entry(
      const std::shared_ptr<_callback_entry>& entry,
      int signal_number,
      uint32_t generation) noexcept {
    if (!entry) return;
    std::function<void(int)> callback;
    std::optional<std::thread::id> previous_thread_id;
    {
      std::unique_lock lock(entry->mutex);
      entry->cv.wait(lock, [&]() {
        return !entry->executing_thread_id.has_value() ||
            *entry->executing_thread_id == std::this_thread::get_id();
      });
      if (!entry->active || !entry->callback ||
          entry->last_notified_generation >= generation) {
        return;
      }
      entry->last_notified_generation = generation;
      previous_thread_id = entry->executing_thread_id;
      entry->executing_thread_id = std::this_thread::get_id();
      callback = entry->callback;
    }
    try {
      callback(signal_number);
    } catch (const std::exception& err) {
      LOG(ERROR) << "Signal callback threw exception: " << err.what();
    } catch (...) {
      LOG(ERROR) << "Signal callback threw an unknown exception.";
    }
    callback = nullptr;
    {
      std::lock_guard lock(entry->mutex);
      entry->executing_thread_id = previous_thread_id;
    }
    entry->cv.notify_all();
  }

  // Snapshots live callbacks under callbacks_mutex and dispatches the signal.
  static void notify_signal_callbacks() noexcept {
    std::vector<std::weak_ptr<_callback_entry>> snapshot;
    int signal_number = 0;
    uint32_t generation = 0;
    {
      std::lock_guard lock(callbacks_mutex);
      const uint64_t state = signal_state.load(std::memory_order_acquire);
      signal_number = unpack_signal(state);
      generation = unpack_generation(state);
      if (signal_number == 0) return;

      std::vector<std::weak_ptr<_callback_entry>>& registry = callbacks();
      std::erase_if(
          registry, [](const std::weak_ptr<_callback_entry>& weak_entry) {
            return weak_entry.expired();
          });
      snapshot = registry;
    }

    for (const std::weak_ptr<_callback_entry>& weak_entry : snapshot) {
      invoke_callback_entry(weak_entry.lock(), signal_number, generation);
    }
  }

private:
  // Drains all queued command bytes from the non-blocking self-pipe.
  pipe_events _drain_pipe() const {
    pipe_events events;
    std::array<unsigned char, 64> buffer{};
    ssize_t count = 0;
    // Loop until the non-blocking read exhausts the pipe (EAGAIN / EWOULDBLOCK)
    // or hits EOF / an unrecoverable error.
    do {
      count = ::read(_read_fd, buffer.data(), buffer.size());
      if (count > 0) {
        for (ssize_t i = 0; i < count; ++i) {
          switch (buffer[i]) {
            case STOP_DISPATCH_LOOP:
              events.stop = true;
              break;
            case NOTIFY_CALLBACKS:
              events.signal = true;
              break;
            default:
              LOG(ERROR) << "Ignoring unrecognized byte in signal pipe: "
                         << static_cast<int>(buffer[i]);
              break;
          }
        }
      } else if (count == 0) {
        events.stop = true;
        break;
      } else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
        events.stop = true;
        break;
      }
    } while (count > 0 || errno == EINTR);
    return events;
  }

  // Blocks on the self-pipe until woken by a signal or destructor stop byte.
  void _dispatch_loop() {
    struct pollfd pfd{};
    pfd.fd = _read_fd;
    pfd.events = POLLIN;

    while (!_stopping.load(std::memory_order_acquire)) {
      const int ready = ::poll(&pfd, /*nfds=*/1, INFINITE_POLL_TIMEOUT);
      if (ready < 0) {
        if (errno == EINTR) continue;
        break;
      }
      // Exit if the pipe errored (POLLERR), is invalid/closed (POLLNVAL), or
      // had its write end hung up (POLLHUP).
      if ((pfd.revents & (POLLERR | POLLNVAL | POLLHUP)) != 0) break;
      // Only read when POLLIN indicates bytes are ready in the pipe.
      if ((pfd.revents & POLLIN) == 0) continue;

      const pipe_events events = _drain_pipe();
      if (events.stop || _stopping.load(std::memory_order_acquire)) break;
      if (events.signal) notify_signal_callbacks();
    }
  }

  int _read_fd = -1;
  int _write_fd = -1;
  std::atomic<bool> _stopping{false};
  std::jthread _thread;
};

extern "C" {

// Async-signal-safe POSIX handler: captures the first signal and wakes pipe.
static void store_shutdown_signal(int signal_number) noexcept {
  uint64_t current = signal_state.load(std::memory_order_acquire);
  while (unpack_signal(current) == 0) {
    const uint64_t next =
        pack_state(unpack_generation(current) + 1, signal_number);
    if (signal_state.compare_exchange_weak(
            current,
            next,
            std::memory_order_acq_rel,
            std::memory_order_acquire)) {
      const int fd = signal_pipe_write_fd.load(std::memory_order_acquire);
      if (fd >= 0) {
        const int saved_errno = errno;
        const ssize_t written =
            ::write(fd, &NOTIFY_CALLBACKS, sizeof(NOTIFY_CALLBACKS));
        (void)written;
        errno = saved_errno;
      }
      break;
    }
  }
}

} // extern "C"

signal_handler::_callback_registration::_callback_registration(
    std::shared_ptr<_callback_entry> entry) noexcept
    : _entry(std::move(entry)) {}

signal_handler::_callback_registration::_callback_registration(
    _callback_registration&& other) noexcept
    : _entry(std::exchange(other._entry, nullptr)) {}

signal_handler::_callback_registration&
signal_handler::_callback_registration::operator=(
    _callback_registration&& other) noexcept {
  if (this != &other) {
    unregister();
    _entry = std::exchange(other._entry, nullptr);
  }
  return *this;
}

signal_handler::_callback_registration::~_callback_registration() {
  unregister();
}

void signal_handler::_callback_registration::unregister() noexcept {
  std::shared_ptr<_callback_entry> entry = std::exchange(_entry, nullptr);
  if (!entry) return;
  std::unique_lock lock(entry->mutex);
  entry->active = false;
  entry->callback = nullptr;
  if (entry->executing_thread_id.has_value() &&
      *entry->executing_thread_id != std::this_thread::get_id()) {
    entry->cv.wait(
        lock, [&]() { return !entry->executing_thread_id.has_value(); });
  }
}

void signal_handler::initialize() {
  std::lock_guard<std::mutex> lock(initialization_mutex);
  if (active_instance.load(std::memory_order_acquire) != nullptr) {
    throw std::logic_error(
        "signal_handler::initialize() may only be called once per process.");
  }

  signal_state.store(0, std::memory_order_release);

  int pipe_fds[2] = {-1, -1};
  if (::pipe2(pipe_fds, O_NONBLOCK | O_CLOEXEC) != 0) {
    throw std::system_error(
        errno, std::generic_category(), "Failed to create signal pipe");
  }
  const auto close_pipe = [&]() noexcept {
    signal_pipe_write_fd.store(-1, std::memory_order_release);
    if (pipe_fds[0] >= 0) ::close(pipe_fds[0]);
    if (pipe_fds[1] >= 0) ::close(pipe_fds[1]);
  };

  signal_pipe_write_fd.store(pipe_fds[1], std::memory_order_release);

  struct sigaction action{};
  action.sa_handler = &store_shutdown_signal;
  if (sigemptyset(&action.sa_mask) != 0) {
    const int saved_errno = errno;
    close_pipe();
    throw std::system_error(
        saved_errno,
        std::generic_category(),
        "Failed to initialize signal mask");
  }
  action.sa_flags = 0;

  struct sigaction previous_sigint{};
  if (sigaction(SIGINT, &action, &previous_sigint) != 0) {
    const int saved_errno = errno;
    close_pipe();
    throw std::system_error(
        saved_errno,
        std::generic_category(),
        "Failed to install SIGINT handler");
  }

  struct sigaction previous_sigterm{};
  if (sigaction(SIGTERM, &action, &previous_sigterm) != 0) {
    const int saved_errno = errno;
    sigaction(SIGINT, &previous_sigint, /*oldact=*/nullptr);
    close_pipe();
    throw std::system_error(
        saved_errno,
        std::generic_category(),
        "Failed to install SIGTERM handler");
  }

  try {
    static _signal_dispatcher dispatcher(pipe_fds[0], pipe_fds[1]);
    (void)dispatcher;
  } catch (...) {
    sigaction(SIGINT, &previous_sigint, /*oldact=*/nullptr);
    sigaction(SIGTERM, &previous_sigterm, /*oldact=*/nullptr);
    close_pipe();
    throw;
  }

  static signal_handler singleton;
  active_instance.store(&singleton, std::memory_order_release);
}

bool signal_handler::is_initialized() noexcept {
  return active_instance.load(std::memory_order_acquire) != nullptr;
}

signal_handler& signal_handler::instance() {
  signal_handler* handler = active_instance.load(std::memory_order_acquire);
  if (handler == nullptr) {
    throw std::logic_error(
        "signal_handler::instance() called before initialize().");
  }
  return *handler;
}

bool signal_handler::has_received_signal() const noexcept {
  return received_signal() != 0;
}

int signal_handler::received_signal() const noexcept {
  return unpack_signal(signal_state.load(std::memory_order_acquire));
}

void signal_handler::reset_signal() noexcept {
  std::lock_guard lock(callbacks_mutex);
  uint64_t current = signal_state.load(std::memory_order_acquire);
  while (unpack_signal(current) != 0) {
    const uint64_t next =
        pack_state(unpack_generation(current), /*signal_number=*/0);
    if (signal_state.compare_exchange_weak(
            current,
            next,
            std::memory_order_acq_rel,
            std::memory_order_acquire)) {
      break;
    }
  }
}

signal_handler::_callback_registration
signal_handler::_on_signal(std::function<void(int)> callback) const {
  if (!callback) {
    throw std::invalid_argument("Signal callback must not be empty.");
  }

  auto entry = std::make_shared<_callback_entry>();
  entry->callback = std::move(callback);

  int immediate_signal = 0;
  uint32_t immediate_generation = 0;
  {
    std::lock_guard lock(callbacks_mutex);
    std::vector<std::weak_ptr<_callback_entry>>& registry =
        _signal_dispatcher::callbacks();
    std::erase_if(
        registry, [](const std::weak_ptr<_callback_entry>& weak_entry) {
          return weak_entry.expired();
        });
    registry.push_back(entry);

    const uint64_t state = signal_state.load(std::memory_order_acquire);
    immediate_signal = unpack_signal(state);
    immediate_generation = unpack_generation(state);
  }

  if (immediate_signal != 0) {
    _signal_dispatcher::invoke_callback_entry(
        entry, immediate_signal, immediate_generation);
  }
  return _callback_registration(std::move(entry));
}

} // namespace howling
