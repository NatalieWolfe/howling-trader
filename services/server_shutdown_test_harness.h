#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace howling::testing {

/**
 * @brief Configuration for running a subprocess server shutdown test.
 */
struct server_shutdown_test_config {
  // Runfiles path to the server binary
  // (e.g. "howling-trader/services/oauth/server").
  std::string binary_runfiles_path;

  // Custom OpenBao KV secrets (path -> serialized JSON object string) to seed
  // in bao_server_fake before starting the child server.
  std::vector<std::pair<std::string, std::string>> bao_secrets = {};

  // Extra CLI flags passed to the server binary (e.g. "--http_port=0").
  std::vector<std::string> extra_args = {};

  // Substring in child stdout/stderr indicating startup readiness.
  std::string ready_log_substring = "gRPC Server listening on ";

  // Optional hook invoked with captured startup output once
  // `ready_log_substring` is observed and before `signal_number` is sent.
  std::function<void(std::string_view ready_output)> on_ready = {};

  std::chrono::milliseconds startup_timeout = std::chrono::seconds(10);
  std::chrono::milliseconds shutdown_timeout = std::chrono::seconds(5);
};

/**
 * @brief Outcome of a subprocess server shutdown test.
 */
struct server_shutdown_result {
  bool exited_normally = false;
  int exit_code = -1;
  int terminating_signal = 0;
  std::chrono::milliseconds shutdown_elapsed{0};
  std::string output;
};

/**
 * @brief Starts a real server binary subprocess against a local
 * `bao_server_fake` and initialized temporary SQLite database, waits for
 * readiness, sends `signal_number` (e.g. `SIGTERM` or `SIGINT`), and waits for
 * exit.
 *
 * @param config
 *  Subprocess binary, OpenBao secrets, extra flags, readiness trigger, and
 *  timeouts.
 * @param signal_number
 *  POSIX signal number to deliver after startup readiness is observed.
 *
 * @throws std::invalid_argument
 *  If configuration fields or `signal_number` are invalid.
 * @throws std::runtime_error
 *  If database initialization, subprocess startup, or readiness wait fails.
 *
 * @return Exit details, elapsed shutdown time, and captured stdout/stderr.
 */
[[nodiscard]] server_shutdown_result run_server_shutdown_test(
    const server_shutdown_test_config& config, int signal_number);

} // namespace howling::testing
