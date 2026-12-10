#include "services/server_shutdown_test_harness.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "absl/flags/declare.h"
#include "absl/flags/flag.h"
#include "absl/flags/reflection.h"
#include "absl/strings/str_cat.h"
#include "environment/runfiles.h"
#include "services/db/sqlite_database.h"
#include "services/mock_security.h"
#include "services/security/bao_server_fake.h"
#include "strings/json.h"
#include "json/value.h"

ABSL_DECLARE_FLAG(std::string, sqlite_db_path);

namespace howling::testing {
namespace {

using ::std::chrono::duration_cast;
using ::std::chrono::milliseconds;
using ::std::chrono::steady_clock;

class fd_guard {
public:
  explicit fd_guard(int fd = -1) : _fd(fd) {}
  fd_guard(const fd_guard&) = delete;
  fd_guard& operator=(const fd_guard&) = delete;

  ~fd_guard() { reset(); }

  int get() const { return _fd; }

  void reset(int fd = -1) {
    if (_fd >= 0) ::close(_fd);
    _fd = fd;
  }

private:
  int _fd = -1;
};

class temp_dir_guard {
public:
  explicit temp_dir_guard(std::filesystem::path path)
      : _path(std::move(path)) {}
  temp_dir_guard(const temp_dir_guard&) = delete;
  temp_dir_guard& operator=(const temp_dir_guard&) = delete;

  ~temp_dir_guard() {
    std::error_code ec;
    std::filesystem::remove_all(_path, ec);
  }

  const std::filesystem::path& path() const { return _path; }

private:
  std::filesystem::path _path;
};

pid_t waitpid_retry(pid_t pid, int* status, int options) {
  while (true) {
    const pid_t result = ::waitpid(pid, status, options);
    if (result == -1 && errno == EINTR) continue;
    return result;
  }
}

class child_process_guard {
public:
  explicit child_process_guard(pid_t pid) : _pid(pid) {}
  child_process_guard(const child_process_guard&) = delete;
  child_process_guard& operator=(const child_process_guard&) = delete;

  ~child_process_guard() {
    if (_pid > 0 && !_reaped) {
      ::kill(_pid, SIGKILL);
      int status = 0;
      waitpid_retry(_pid, &status, 0);
      _reaped = true;
    }
  }

  void mark_reaped() { _reaped = true; }

private:
  pid_t _pid = -1;
  bool _reaped = false;
};

std::filesystem::path make_unique_temp_dir() {
  std::filesystem::path base_dir;
  const char* test_tmpdir = std::getenv("TEST_TMPDIR");
  if (test_tmpdir != nullptr && test_tmpdir[0] != '\0') {
    base_dir = std::filesystem::path{test_tmpdir};
  } else {
    base_dir = std::filesystem::temp_directory_path();
  }
  std::filesystem::create_directories(base_dir);

  std::string tmpl = (base_dir / "server_shutdown_XXXXXX").string();
  if (::mkdtemp(tmpl.data()) == nullptr) {
    throw std::runtime_error(
        absl::StrCat(
            "Failed to create temporary directory: ", std::strerror(errno)));
  }
  return std::filesystem::path{tmpl};
}

void initialize_sqlite_db(const std::filesystem::path& db_path) {
  absl::FlagSaver flag_saver;
  absl::SetFlag(&FLAGS_sqlite_db_path, db_path.string());
  mock_security_client mock_security;
  sqlite_database db(mock_security);
  db.upgrade_schema("").get();
}

void set_nonblocking(int fd) {
  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags == -1) {
    throw std::runtime_error(
        absl::StrCat("fcntl(F_GETFL) failed: ", std::strerror(errno)));
  }
  if (::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
    throw std::runtime_error(
        absl::StrCat("fcntl(F_SETFL) failed: ", std::strerror(errno)));
  }
}

bool drain_pipe(int fd, std::string& output) {
  std::array<char, 4096> buffer{};
  while (true) {
    const ssize_t bytes_read = ::read(fd, buffer.data(), buffer.size());
    if (bytes_read > 0) {
      output.append(buffer.data(), static_cast<size_t>(bytes_read));
      continue;
    }
    if (bytes_read == 0) return true;
    if (errno == EINTR) continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return false;
    return true;
  }
}

void populate_exit_status(int status, server_shutdown_result& result) {
  if (WIFEXITED(status)) {
    result.exited_normally = true;
    result.exit_code = WEXITSTATUS(status);
    result.terminating_signal = 0;
  } else if (WIFSIGNALED(status)) {
    result.exited_normally = false;
    result.exit_code = -1;
    result.terminating_signal = WTERMSIG(status);
  }
}

std::string
format_exit_summary(int status, std::string_view prefix, std::string_view out) {
  if (WIFEXITED(status)) {
    return absl::StrCat(
        prefix, " with exit code ", WEXITSTATUS(status), ".\nOutput:\n", out);
  }
  if (WIFSIGNALED(status)) {
    return absl::StrCat(
        prefix, " due to signal ", WTERMSIG(status), ".\nOutput:\n", out);
  }
  return absl::StrCat(prefix, ".\nOutput:\n", out);
}

void validate_config(
    const server_shutdown_test_config& config, int signal_number) {
  if (config.binary_runfiles_path.empty()) {
    throw std::invalid_argument("binary_runfiles_path must not be empty.");
  }
  if (config.ready_log_substring.empty()) {
    throw std::invalid_argument("ready_log_substring must not be empty.");
  }
  if (config.startup_timeout <= milliseconds::zero()) {
    throw std::invalid_argument("startup_timeout must be positive.");
  }
  if (config.shutdown_timeout <= milliseconds::zero()) {
    throw std::invalid_argument("shutdown_timeout must be positive.");
  }
  if (signal_number <= 0) {
    throw std::invalid_argument("signal_number must be positive.");
  }
}

} // namespace

server_shutdown_result run_server_shutdown_test(
    const server_shutdown_test_config& config, int signal_number) {
  validate_config(config, signal_number);

  security::bao_server_fake bao(/*configure_flags=*/false, /*use_ssl=*/false);
  bao.enable_valid_pki_certificates();
  for (const auto& [path, json_str] : config.bao_secrets) {
    Json::Value secret = to_json(json_str);
    if (!secret.isObject()) {
      throw std::invalid_argument(
          absl::StrCat(
              "OpenBao secret for path '", path, "' must be a JSON object."));
    }
    bao.set_secret(path, secret);
  }
  bao.start();

  const temp_dir_guard temp_dir(make_unique_temp_dir());
  const std::filesystem::path db_path = temp_dir.path() / "test.db";
  initialize_sqlite_db(db_path);

  const std::string binary_path = runfile(config.binary_runfiles_path);
  if (binary_path.empty() || !std::filesystem::exists(binary_path)) {
    throw std::runtime_error(
        absl::StrCat(
            "Server binary not found in runfiles: ",
            config.binary_runfiles_path));
  }

  std::vector<std::string> args;
  args.reserve(6 + config.extra_args.size());
  args.push_back(binary_path);
  args.push_back("--logging_always_flush=true");
  args.push_back("--database=sqlite");
  args.push_back(absl::StrCat("--sqlite_db_path=", db_path.string()));
  args.push_back(absl::StrCat("--bao_address=http://127.0.0.1:", bao.port()));
  args.push_back("--grpc_address=127.0.0.1:0");
  for (const std::string& extra_arg : config.extra_args) {
    args.push_back(extra_arg);
  }

  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (std::string& arg : args) argv.push_back(arg.data());
  argv.push_back(nullptr);

  int pipe_fds[2] = {-1, -1};
  if (::pipe(pipe_fds) != 0) {
    throw std::runtime_error(
        absl::StrCat("pipe() failed: ", std::strerror(errno)));
  }
  fd_guard pipe_read_fd(pipe_fds[0]);
  fd_guard pipe_write_fd(pipe_fds[1]);

  const pid_t pid = ::fork();
  if (pid < 0) {
    throw std::runtime_error(
        absl::StrCat("fork() failed: ", std::strerror(errno)));
  }

  if (pid == 0) {
    // Only async-signal-safe calls between fork() and execv().
    sigset_t unblock_set;
    sigemptyset(&unblock_set);
    sigaddset(&unblock_set, SIGINT);
    sigaddset(&unblock_set, SIGTERM);
    sigprocmask(SIG_UNBLOCK, &unblock_set, nullptr);

    ::close(pipe_fds[0]);
    while (::dup2(pipe_fds[1], STDOUT_FILENO) == -1) {
      if (errno != EINTR) ::_exit(127);
    }
    while (::dup2(pipe_fds[1], STDERR_FILENO) == -1) {
      if (errno != EINTR) ::_exit(127);
    }
    if (pipe_fds[1] != STDOUT_FILENO && pipe_fds[1] != STDERR_FILENO) {
      ::close(pipe_fds[1]);
    }

    ::execv(binary_path.c_str(), argv.data());
    ::_exit(127);
  }

  pipe_write_fd.reset();
  child_process_guard child_guard(pid);
  set_nonblocking(pipe_read_fd.get());

  server_shutdown_result result;
  const steady_clock::time_point startup_deadline =
      steady_clock::now() + config.startup_timeout;
  bool pipe_eof = false;
  bool ready = false;

  while (steady_clock::now() < startup_deadline) {
    pipe_eof = drain_pipe(pipe_read_fd.get(), result.output) || pipe_eof;
    if (result.output.find(config.ready_log_substring) != std::string::npos) {
      ready = true;
      break;
    }

    int status = 0;
    const pid_t wait_res = waitpid_retry(pid, &status, WNOHANG);
    if (wait_res == -1) {
      throw std::runtime_error(
          absl::StrCat(
              "waitpid() failed during startup: ", std::strerror(errno)));
    }
    if (wait_res == pid) {
      child_guard.mark_reaped();
      drain_pipe(pipe_read_fd.get(), result.output);
      throw std::runtime_error(format_exit_summary(
          status, "Server exited before becoming ready", result.output));
    }

    const milliseconds remaining =
        duration_cast<milliseconds>(startup_deadline - steady_clock::now());
    if (remaining <= milliseconds::zero()) break;

    const int step_ms =
        static_cast<int>(std::clamp<int64_t>(remaining.count(), 1, 20));
    if (!pipe_eof) {
      pollfd pfd{.fd = pipe_read_fd.get(), .events = POLLIN, .revents = 0};
      const int poll_res = ::poll(&pfd, 1, step_ms);
      if (poll_res < 0) {
        if (errno == EINTR) continue;
        throw std::runtime_error(
            absl::StrCat(
                "poll() failed during startup: ", std::strerror(errno)));
      }
      if (poll_res > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        pipe_eof = drain_pipe(pipe_read_fd.get(), result.output) || pipe_eof;
        if (result.output.find(config.ready_log_substring) !=
            std::string::npos) {
          ready = true;
          break;
        }
        if ((pfd.revents & POLLHUP) != 0) pipe_eof = true;
      }
    } else {
      std::this_thread::sleep_for(milliseconds(step_ms));
    }
  }

  if (!ready) {
    ::kill(pid, SIGKILL);
    int status = 0;
    if (waitpid_retry(pid, &status, 0) == pid) child_guard.mark_reaped();
    drain_pipe(pipe_read_fd.get(), result.output);
    throw std::runtime_error(
        absl::StrCat(
            "Timed out waiting for server readiness substring '",
            config.ready_log_substring,
            "' after ",
            config.startup_timeout.count(),
            "ms.\nOutput:\n",
            result.output));
  }

  if (config.on_ready) config.on_ready(result.output);

  const steady_clock::time_point signal_sent_at = steady_clock::now();
  if (::kill(pid, signal_number) != 0 && errno != ESRCH) {
    throw std::runtime_error(
        absl::StrCat(
            "Failed to send signal ",
            signal_number,
            ": ",
            std::strerror(errno)));
  }

  const steady_clock::time_point shutdown_deadline =
      signal_sent_at + config.shutdown_timeout;
  while (true) {
    pipe_eof = drain_pipe(pipe_read_fd.get(), result.output) || pipe_eof;

    int status = 0;
    const pid_t wait_res = waitpid_retry(pid, &status, WNOHANG);
    if (wait_res == -1) {
      throw std::runtime_error(
          absl::StrCat(
              "waitpid() failed during shutdown: ", std::strerror(errno)));
    }
    if (wait_res == pid) {
      result.shutdown_elapsed =
          duration_cast<milliseconds>(steady_clock::now() - signal_sent_at);
      child_guard.mark_reaped();
      drain_pipe(pipe_read_fd.get(), result.output);
      populate_exit_status(status, result);
      return result;
    }

    const milliseconds remaining =
        duration_cast<milliseconds>(shutdown_deadline - steady_clock::now());
    if (remaining <= milliseconds::zero()) break;

    const int step_ms =
        static_cast<int>(std::clamp<int64_t>(remaining.count(), 1, 10));
    if (!pipe_eof) {
      pollfd pfd{.fd = pipe_read_fd.get(), .events = POLLIN, .revents = 0};
      const int poll_res = ::poll(&pfd, 1, step_ms);
      if (poll_res < 0) {
        if (errno == EINTR) continue;
        throw std::runtime_error(
            absl::StrCat(
                "poll() failed during shutdown: ", std::strerror(errno)));
      }
      if (poll_res > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        pipe_eof = drain_pipe(pipe_read_fd.get(), result.output) || pipe_eof;
        if ((pfd.revents & POLLHUP) != 0) pipe_eof = true;
      }
    } else {
      std::this_thread::sleep_for(milliseconds(step_ms));
    }
  }

  result.shutdown_elapsed =
      duration_cast<milliseconds>(steady_clock::now() - signal_sent_at);
  ::kill(pid, SIGKILL);
  int status = 0;
  if (waitpid_retry(pid, &status, 0) == pid) {
    child_guard.mark_reaped();
    populate_exit_status(status, result);
  }
  drain_pipe(pipe_read_fd.get(), result.output);
  return result;
}

} // namespace howling::testing
