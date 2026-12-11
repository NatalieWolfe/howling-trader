#pragma once

#include <functional>
#include <memory>

namespace howling {

/**
 * @brief Process-wide singleton that captures shutdown signals and dispatches
 * asynchronous signal callbacks.
 *
 * Installs async-signal-safe handlers for SIGINT and SIGTERM exactly once per
 * process via initialize(). The first received signal is preserved until
 * cleared with reset_signal(), and registered on_signal() callbacks are invoked
 * asynchronously on an internal dispatcher thread woken via a non-blocking
 * self-pipe.
 *
 * Thread safety: All methods on this class are thread-safe. Signal delivery
 * writes through a lock-free atomic and non-blocking pipe write and is
 * async-signal-safe.
 */
class signal_handler {
public:
  struct callback_entry;

  /**
   * @brief Scoped RAII handle for a registered signal callback.
   *
   * Automatically unregisters the callback on destruction. If the callback is
   * currently executing on another thread, unregister() and destruction wait
   * for execution to finish before returning.
   */
  class callback_registration {
  public:
    callback_registration() = default;
    callback_registration(const callback_registration&) = delete;
    callback_registration& operator=(const callback_registration&) = delete;
    callback_registration(callback_registration&& other) noexcept;
    callback_registration& operator=(callback_registration&& other) noexcept;
    ~callback_registration();

    /**
     * @brief Unregisters the callback and waits for any in-flight invocation on
     * another thread to finish.
     */
    void unregister() noexcept;

  private:
    friend class signal_handler;
    explicit callback_registration(
        std::shared_ptr<callback_entry> entry) noexcept;

    std::shared_ptr<callback_entry> _entry;
  };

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

  /**
   * @brief Registers a callback to be invoked when a shutdown signal arrives.
   *
   * The callback receives the captured signal number (e.g. SIGINT or SIGTERM).
   * If a signal has already been received, the callback is invoked
   * synchronously before returning. The registration remains active until
   * unregistered or destroyed, so if reset_signal() is called in tests, future
   * signals will also invoke the callback (at most once per signal capture).
   *
   * @throws std::invalid_argument If callback is empty.
   */
  [[nodiscard]] callback_registration
  on_signal(std::function<void(int)> callback) const;

private:
  signal_handler() = default;
  ~signal_handler() = default;
};

} // namespace howling
