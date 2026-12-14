#pragma once

#include <functional>
#include <memory>

namespace howling {

/**
 * @brief Process-wide singleton that captures shutdown signals and dispatches
 * asynchronous notifications to cancellation handles.
 *
 * Installs async-signal-safe handlers for SIGINT and SIGTERM exactly once per
 * process via initialize(). The first received signal is preserved until
 * cleared with reset_signal(). Clients should register shutdown callbacks
 * through `howling::cancellation` rather than attaching to `signal_handler`
 * directly.
 *
 * Thread safety: All methods on this class are thread-safe. Signal delivery
 * writes through a lock-free atomic and non-blocking pipe write and is
 * async-signal-safe.
 */
class signal_handler {
public:
  signal_handler(const signal_handler&) = delete;
  signal_handler& operator=(const signal_handler&) = delete;
  signal_handler(signal_handler&&) = delete;
  signal_handler& operator=(signal_handler&&) = delete;

  /**
   * @brief Initializes the process-wide signal handler singleton.
   *
   * Creates the internal self-pipe, starts the signal dispatcher thread, and
   * installs async-signal-safe SIGINT and SIGTERM handlers via sigaction. This
   * function may only be called once per binary.
   *
   * @throws std::logic_error If initialize() has already been called.
   * @throws std::system_error If creating the signal pipe or installing a POSIX
   *   signal handler fails.
   */
  static void initialize();

  /**
   * @brief Returns whether the signal handler singleton has been initialized.
   */
  [[nodiscard]] static bool is_initialized() noexcept;

  /**
   * @brief Returns the initialized process-wide signal handler singleton.
   *
   * @throws std::logic_error If initialize() has not been called yet.
   */
  [[nodiscard]] static signal_handler& instance();

  /**
   * @brief Returns whether a shutdown signal has been received.
   */
  [[nodiscard]] bool has_received_signal() const noexcept;

  /**
   * @brief Returns the first received shutdown signal number, or 0 if none.
   */
  [[nodiscard]] int received_signal() const noexcept;

  /**
   * @brief Clears any recorded shutdown signal.
   *
   * Intended primarily for tests or explicit recovery after handling a signal.
   */
  void reset_signal() noexcept;

private:
  friend class cancellation;
  friend struct signal_handler_test_peer;

  struct _callback_entry;
  class _signal_dispatcher;

  /**
   * @brief Scoped RAII handle for a registered internal signal callback.
   *
   * Automatically unregisters the callback on destruction. If the callback is
   * currently executing on another thread, unregister() and destruction wait
   * for execution to finish before returning.
   */
  class _callback_registration {
  public:
    _callback_registration() = default;
    _callback_registration(const _callback_registration&) = delete;
    _callback_registration& operator=(const _callback_registration&) = delete;
    _callback_registration(_callback_registration&& other) noexcept;
    _callback_registration& operator=(_callback_registration&& other) noexcept;
    ~_callback_registration();

    /**
     * @brief Unregisters the callback and waits for any in-flight invocation on
     * another thread to finish.
     */
    void unregister() noexcept;

  private:
    friend class signal_handler;
    explicit _callback_registration(
        std::shared_ptr<_callback_entry> entry) noexcept;

    std::shared_ptr<_callback_entry> _entry;
  };

  /**
   * @brief Registers an internal callback invoked when a shutdown signal
   * arrives (used by `cancellation`).
   *
   * If a signal has already been received, invokes callback synchronously
   * before returning. Remains active until unregistered or destroyed so future
   * signals after reset_signal() also invoke the callback (at most once per
   * signal capture).
   *
   * @throws std::invalid_argument If callback is empty.
   */
  [[nodiscard]] _callback_registration
  _on_signal(std::function<void(int)> callback) const;

  signal_handler() = default;
  ~signal_handler() = default;
};

} // namespace howling
