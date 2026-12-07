#include "services/mcp/http_server.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "boost/asio/dispatch.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ip/address.hpp"
#include "boost/asio/ip/tcp.hpp"
#include "boost/asio/post.hpp"
#include "boost/asio/strand.hpp"
#include "boost/asio/thread_pool.hpp"
#include "boost/beast/core/error.hpp"
#include "boost/beast/core/flat_buffer.hpp"
#include "boost/beast/core/tcp_stream.hpp"
#include "boost/beast/http/error.hpp"
#include "boost/beast/http/field.hpp"
#include "boost/beast/http/message.hpp"
#include "boost/beast/http/parser.hpp"
#include "boost/beast/http/read.hpp"
#include "boost/beast/http/status.hpp"
#include "boost/beast/http/string_body.hpp"
#include "boost/beast/http/verb.hpp"
#include "boost/beast/http/write.hpp"
#include "boost/system/result.hpp"
#include "boost/url/host_type.hpp"
#include "boost/url/ipv4_address.hpp"
#include "boost/url/ipv6_address.hpp"
#include "boost/url/parse.hpp"
#include "boost/url/scheme.hpp"
#include "boost/url/url_view.hpp"
#include "strings/format.h"
#include "strings/json.h"
#include "strings/trim.h"
#include "json/value.h"

namespace howling::mcp {
namespace {

namespace asio = ::boost::asio;
namespace beast = ::boost::beast;
namespace http = ::boost::beast::http;
namespace urls = ::boost::urls;

using http_response = http::response<http::string_body>;
using http_request = http::request<http::string_body>;

// Parses an HTTP quality factor (`qvalue`) in [0.0, 1.0] (e.g., "0.9", "1",
// "0.000") per RFC 9110 §12.4.2. Returns `std::nullopt` for malformed values.
std::optional<double> parse_quality_value(std::string_view value) {
  value = trim(value);
  if (value.empty() || (value.front() != '0' && value.front() != '1')) {
    return std::nullopt;
  }

  double parsed = 0.0;
  const char* const end = value.data() + value.size();
  const std::from_chars_result result =
      std::from_chars(value.data(), end, parsed, std::chars_format::fixed);
  if (result.ec != std::errc{} || result.ptr != end) return std::nullopt;
  if (parsed < 0.0 || parsed > 1.0) return std::nullopt;
  return parsed;
}

// Extracts the `q` parameter from the semicolon-delimited parameter list after
// a media range, e.g. "charset=utf-8; q=0.8" -> 0.8 (defaults to 1.0 when
// omitted; returns `std::nullopt` when `q` is malformed).
std::optional<double> extract_quality_factor(std::string_view parameters) {
  std::size_t position = 0;
  while (position <= parameters.size()) {
    const std::size_t semicolon = parameters.find(';', position);
    const std::string_view parameter = semicolon == std::string_view::npos
        ? parameters.substr(position)
        : parameters.substr(position, semicolon - position);

    const std::size_t equals = parameter.find('=');
    if (equals != std::string_view::npos) {
      const std::string key = to_lower(trim(parameter.substr(0, equals)));
      if (key == "q") {
        return parse_quality_value(parameter.substr(equals + 1));
      }
    }

    if (semicolon == std::string_view::npos) break;
    position = semicolon + 1;
  }
  return 1.0;
}

// Evaluates all `Accept` headers according to RFC 9110 §12.5.1
// (https://www.ietf.org/ietf-ftp/rfc/rfc9110.pdf#name-accept) for
// `application/json`, e.g. "text/html;q=0.5, application/json;q=0.9" or
// "application/json;q=0, */*;q=1".
bool accepts_json_response(const http_request& request) {
  auto [accept_begin, accept_end] = request.equal_range(http::field::accept);
  bool specifies_accept_media_type = false;
  std::optional<double> exact_quality;
  std::optional<double> type_wildcard_quality;
  std::optional<double> any_wildcard_quality;

  for (auto itr = accept_begin; itr != accept_end; ++itr) {
    const std::string_view header_value = trim(itr->value());
    if (header_value.empty()) continue;
    specifies_accept_media_type = true;

    // Parse comma-separated media ranges such as
    // "text/html;q=0.5, application/json;q=0.9".
    std::size_t position = 0;
    while (position <= header_value.size()) {
      const std::size_t comma = header_value.find(',', position);
      const std::string_view part = comma == std::string_view::npos
          ? header_value.substr(position)
          : header_value.substr(position, comma - position);

      const std::size_t semicolon = part.find(';');
      const std::string media_range = to_lower(trim(
          semicolon == std::string_view::npos ? part
                                              : part.substr(0, semicolon)));
      const std::optional<double> quality = semicolon == std::string_view::npos
          ? std::optional<double>(1.0)
          : extract_quality_factor(part.substr(semicolon + 1));

      if (!quality) {
        LOG(WARNING) << "Ignoring Accept media range with malformed quality "
                        "value: "
                     << trim(part);
      } else if (media_range == "application/json") {
        if (exact_quality < *quality) exact_quality = *quality;
      } else if (media_range == "application/*") {
        if (type_wildcard_quality < *quality) type_wildcard_quality = *quality;
      } else if (media_range == "*/*") {
        if (any_wildcard_quality < *quality) any_wildcard_quality = *quality;
      }

      if (comma == std::string_view::npos) break;
      position = comma + 1;
    }
  }

  if (!specifies_accept_media_type) return true;
  // Honor RFC 9110 media-range specificity: an explicit
  // `application/json;q=0` overrides a broader wildcard such as `*/*;q=1`.
  if (exact_quality) return *exact_quality > 0.0;
  if (type_wildcard_quality) return *type_wildcard_quality > 0.0;
  return any_wildcard_quality > 0.0;
}

std::string_view extract_request_path(std::string_view target) {
  const std::size_t query_position = target.find('?');
  return query_position == std::string_view::npos
      ? target
      : target.substr(0, query_position);
}

http_response make_json_response(
    http::status status,
    unsigned int version,
    bool keep_alive,
    std::string body) {
  http_response response{status, version};
  response.keep_alive(keep_alive);
  response.set(http::field::content_type, "application/json");
  response.body() = std::move(body);
  response.prepare_payload();
  return response;
}

http_response make_empty_response(
    http::status status, unsigned int version, bool keep_alive) {
  http_response response{status, version};
  response.keep_alive(keep_alive);
  response.prepare_payload();
  return response;
}

} // namespace

bool is_allowed_loopback_origin(std::string_view origin) {
  if (origin.empty()) return false;

  const boost::system::result<urls::url_view> parsed = urls::parse_uri(origin);
  if (!parsed) return false;

  const urls::url_view& url = *parsed;
  if (!url.has_authority()) return false;
  if (url.scheme_id() != urls::scheme::http &&
      url.scheme_id() != urls::scheme::https) {
    return false;
  }

  // Reject any userinfo, path, query, or fragment components.
  if (url.has_userinfo() || !url.encoded_path().empty() || url.has_query() ||
      url.has_fragment()) {
    return false;
  }

  // If a port is specified, require a valid non-zero port number (1-65535).
  if (url.has_port() && (url.port().empty() || url.port_number() == 0)) {
    return false;
  }

  switch (url.host_type()) {
    case urls::host_type::ipv4:
      return url.host_ipv4_address() == urls::ipv4_address::loopback();
    case urls::host_type::ipv6:
      return url.host_ipv6_address() == urls::ipv6_address::loopback();
    case urls::host_type::name:
      return to_lower(url.encoded_host()) == "localhost";
    default:
      return false;
  }
}

struct mcp_http_server::implementation :
    public std::enable_shared_from_this<mcp_http_server::implementation> {
  class http_session;
  class in_flight_guard;

  asio::io_context& io_context;
  asio::ip::tcp::acceptor acceptor;
  const mcp_dispatcher& dispatcher;
  std::size_t worker_thread_count;
  asio::thread_pool worker_pool;
  std::size_t max_body_bytes;
  std::chrono::seconds request_timeout;
  std::chrono::steady_clock::time_point started_at;
  unsigned short bound_port;
  std::atomic<bool> started{false};
  std::atomic<std::size_t> in_flight_request_count{0};
  std::atomic<std::uint64_t> total_request_count{0};
  std::atomic<std::uint64_t> error_response_count{0};
  std::mutex state_mutex;
  bool stopped = false;
  std::unordered_map<http_session*, std::weak_ptr<http_session>>
      active_sessions;
  std::once_flag join_once;

  implementation(
      asio::io_context& io_context,
      const mcp_dispatcher& dispatcher,
      const http_server_options& options)
      : io_context(io_context), acceptor(asio::make_strand(io_context)),
        dispatcher(dispatcher), worker_thread_count(options.worker_threads),
        worker_pool(options.worker_threads),
        max_body_bytes(options.max_body_bytes),
        request_timeout(options.request_timeout),
        started_at(std::chrono::steady_clock::now()), bound_port(0) {
    const asio::ip::address address =
        asio::ip::make_address(options.bind_address);
    const asio::ip::tcp::endpoint endpoint(address, options.port);

    acceptor.open(endpoint.protocol());
    acceptor.set_option(asio::socket_base::reuse_address(true));
    acceptor.bind(endpoint);
    acceptor.listen(asio::socket_base::max_listen_connections);
    bound_port = acceptor.local_endpoint().port();
  }

  bool is_stopped() {
    std::lock_guard<std::mutex> lock(state_mutex);
    return stopped;
  }

  void unregister_session(http_session* session) {
    std::lock_guard<std::mutex> lock(state_mutex);
    active_sessions.erase(session);
  }

  std::size_t active_session_count() {
    std::lock_guard<std::mutex> lock(state_mutex);
    return active_sessions.size();
  }

  std::chrono::seconds uptime() const {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - started_at);
  }

  void do_accept();
  void stop();
};

/**
 * @brief Move-only RAII guard tracking an in-flight worker-pool dispatch.
 *
 * Increments `in_flight_request_count` on construction and decrements it once
 * via `release()` or destruction. Construct before posting to `worker_pool`,
 * move into the worker task, and call `release()` before posting the HTTP
 * response back to the I/O strand so the count drops before the client
 * observes completion while still decrementing on any exception or failed post.
 */
class mcp_http_server::implementation::in_flight_guard {
public:
  explicit in_flight_guard(std::shared_ptr<implementation> server)
      : _server(std::move(server)) {
    _server->in_flight_request_count.fetch_add(1, std::memory_order_relaxed);
  }

  in_flight_guard(const in_flight_guard&) = delete;
  in_flight_guard& operator=(const in_flight_guard&) = delete;

  in_flight_guard(in_flight_guard&& other) noexcept
      : _server(std::move(other._server)) {}

  in_flight_guard& operator=(in_flight_guard&& other) noexcept {
    if (this != &other) {
      release();
      _server = std::move(other._server);
    }
    return *this;
  }

  ~in_flight_guard() { release(); }

  void release() noexcept {
    if (_server) {
      _server->in_flight_request_count.fetch_sub(1, std::memory_order_relaxed);
      _server.reset();
    }
  }

private:
  std::shared_ptr<implementation> _server;
};

class mcp_http_server::implementation::http_session :
    public std::enable_shared_from_this<http_session> {
public:
  http_session(
      asio::ip::tcp::socket socket,
      std::shared_ptr<mcp_http_server::implementation> server)
      : _stream(std::move(socket)), _server(std::move(server)) {}

  ~http_session() { _server->unregister_session(this); }

  void start() {
    std::shared_ptr<http_session> self = shared_from_this();
    asio::dispatch(_stream.get_executor(), [self]() { self->_read_request(); });
  }

  void close() {
    std::shared_ptr<http_session> self = shared_from_this();
    asio::post(_stream.get_executor(), [self]() { self->_force_close(); });
  }

private:
  void _read_request() {
    if (_closed) return;

    _parser.emplace();
    _parser->body_limit(_server->max_body_bytes);
    _stream.expires_after(_server->request_timeout);

    std::shared_ptr<http_session> self = shared_from_this();
    http::async_read(
        _stream,
        _buffer,
        *_parser,
        [self](beast::error_code error_code, std::size_t) {
          self->_after_read(error_code);
        });
  }

  void _after_read(beast::error_code error_code) {
    if (_closed) return;

    if (error_code == http::error::end_of_stream) {
      _close_gracefully();
      return;
    }
    if (error_code == http::error::body_limit) {
      _server->total_request_count.fetch_add(1, std::memory_order_relaxed);
      _write_response(make_json_response(
          http::status::payload_too_large,
          /*version=*/11,
          /*keep_alive=*/false,
          R"({"error":"Request body too large"})"));
      return;
    }
    if (error_code) {
      if (error_code != asio::error::operation_aborted &&
          error_code != beast::error::timeout &&
          error_code != asio::error::connection_reset) {
        LOG(WARNING) << "MCP HTTP read error: " << error_code.message();
      }
      _force_close();
      return;
    }

    http_request request = _parser->release();
    _handle_request(std::move(request));
  }

  void _handle_request(http_request request) {
    _server->total_request_count.fetch_add(1, std::memory_order_relaxed);
    const unsigned int version = request.version();
    const bool keep_alive = request.keep_alive();
    const std::string_view path = extract_request_path(request.target());

    if (path == "/status") {
      _handle_status_request(request);
      return;
    }

    if (path == "/mcp") {
      _handle_mcp_request(std::move(request));
      return;
    }

    _write_response(make_json_response(
        http::status::not_found,
        version,
        keep_alive,
        R"({"error":"Not found"})"));
  }

  void _handle_mcp_request(http_request request) {
    const unsigned int version = request.version();
    const bool keep_alive = request.keep_alive();

    // GET (SSE stream) and DELETE (session teardown) intentionally return 405
    // on this stateless MCP server.
    if (request.method() != http::verb::post) {
      http_response response = make_json_response(
          http::status::method_not_allowed,
          version,
          keep_alive,
          R"({"error":"Method not allowed"})");
      response.set(http::field::allow, "POST");
      _write_response(std::move(response));
      return;
    }

    if (!_has_valid_origin(request)) {
      _write_response(make_json_response(
          http::status::forbidden,
          version,
          keep_alive,
          R"({"error":"Forbidden origin"})"));
      return;
    }

    if (!accepts_json_response(request)) {
      _write_response(make_json_response(
          http::status::not_acceptable,
          version,
          keep_alive,
          R"({"error":"Not acceptable"})"));
      return;
    }

    if (!_dispatch_mcp_request(
            std::move(request.body()), version, keep_alive)) {
      _write_response(make_json_response(
          http::status::service_unavailable,
          version,
          /*keep_alive=*/false,
          R"({"error":"Server shutting down"})"));
    }
  }

  bool _dispatch_mcp_request(
      std::string body, unsigned int version, bool keep_alive) {
    std::shared_ptr<http_session> self = shared_from_this();
    // Hold `state_mutex` while checking `stopped` and posting to the worker
    // pool so `stop()` cannot join the pool while new work is being enqueued.
    std::lock_guard<std::mutex> lock(_server->state_mutex);
    if (_server->stopped) return false;

    implementation::in_flight_guard guard(_server);

    // Offload JSON-RPC dispatch to the worker thread pool so slow handlers
    // never block network I/O or /status probes.
    asio::post(
        _server->worker_pool,
        [self,
         body = std::move(body),
         version,
         keep_alive,
         guard = std::move(guard)]() mutable {
          http_response response =
              self->_run_mcp_dispatch(body, version, keep_alive);
          guard.release();
          asio::post(
              self->_stream.get_executor(),
              [self, response = std::move(response)]() mutable {
                self->_write_response(std::move(response));
              });
        });
    return true;
  }

  http_response _run_mcp_dispatch(
      std::string_view body, unsigned int version, bool keep_alive) const {
    try {
      const dispatch_result result = _server->dispatcher.dispatch(body);
      if (!result.has_response()) {
        return make_empty_response(http::status::accepted, version, keep_alive);
      }
      return make_json_response(
          http::status::ok, version, keep_alive, to_string(*result.response));
    } catch (const std::exception& error) {
      LOG(ERROR) << "MCP HTTP dispatch error: " << error.what();
    } catch (...) {
      LOG(ERROR) << "MCP HTTP dispatch failed with unknown exception.";
    }
    return make_json_response(
        http::status::internal_server_error,
        version,
        keep_alive,
        R"({"error":"Internal server error"})");
  }

  static bool _has_valid_origin(const http_request& request) {
    auto [origin_begin, origin_end] = request.equal_range(http::field::origin);
    if (origin_begin == origin_end) return true;
    auto next_origin = origin_begin;
    ++next_origin;
    return next_origin == origin_end &&
        is_allowed_loopback_origin(origin_begin->value());
  }

  void _handle_status_request(const http_request& request) {
    const unsigned int version = request.version();
    const bool keep_alive = request.keep_alive();
    if (request.method() != http::verb::get) {
      http_response response = make_json_response(
          http::status::method_not_allowed,
          version,
          keep_alive,
          R"({"error":"Method not allowed"})");
      response.set(http::field::allow, "GET");
      _write_response(std::move(response));
      return;
    }

    // Handle health checks directly on the I/O strand without touching the
    // worker thread pool.
    const server_info& info = _server->dispatcher.info();
    Json::Value payload(Json::objectValue);
    payload["status"] = "ok";
    payload["server_name"] = info.name;
    payload["server_version"] = info.version;
    payload["tool_count"] =
        static_cast<Json::UInt64>(_server->dispatcher.tool_count());
    payload["resource_count"] =
        static_cast<Json::UInt64>(_server->dispatcher.resource_count());
    payload["uptime_seconds"] =
        static_cast<Json::Int64>(_server->uptime().count());
    payload["active_sessions"] =
        static_cast<Json::UInt64>(_server->active_session_count());
    payload["worker_threads"] =
        static_cast<Json::UInt64>(_server->worker_thread_count);
    payload["in_flight_requests"] = static_cast<Json::UInt64>(
        _server->in_flight_request_count.load(std::memory_order_relaxed));
    payload["total_requests"] = static_cast<Json::UInt64>(
        _server->total_request_count.load(std::memory_order_relaxed));
    payload["error_responses"] = static_cast<Json::UInt64>(
        _server->error_response_count.load(std::memory_order_relaxed));
    _write_response(make_json_response(
        http::status::ok, version, keep_alive, to_string(payload)));
  }

  void _write_response(http_response response) {
    if (_closed) return;
    if (response.result_int() >= 400) {
      _server->error_response_count.fetch_add(1, std::memory_order_relaxed);
    }

    _response = std::move(response);
    _stream.expires_after(_server->request_timeout);

    std::shared_ptr<http_session> self = shared_from_this();
    const bool keep_alive = _response.keep_alive();
    http::async_write(
        _stream,
        _response,
        [self, keep_alive](beast::error_code error_code, std::size_t) {
          self->_after_write(error_code, keep_alive);
        });
  }

  void _after_write(beast::error_code error_code, bool keep_alive) {
    if (_closed) return;

    if (error_code) {
      if (error_code != asio::error::operation_aborted &&
          error_code != beast::error::timeout &&
          error_code != asio::error::broken_pipe &&
          error_code != asio::error::connection_reset) {
        LOG(WARNING) << "MCP HTTP write error: " << error_code.message();
      }
      _force_close();
      return;
    }

    if (!keep_alive) {
      _close_gracefully();
      return;
    }

    _read_request();
  }

  void _close_gracefully() {
    if (_closed) return;
    _closed = true;
    beast::error_code ignore_error;
    _stream.socket().shutdown(
        asio::ip::tcp::socket::shutdown_send, ignore_error);
    _stream.close();
  }

  void _force_close() {
    if (_closed) return;
    _closed = true;
    beast::error_code ignore_error;
    _stream.socket().shutdown(
        asio::ip::tcp::socket::shutdown_both, ignore_error);
    _stream.close();
  }

  beast::tcp_stream _stream;
  std::shared_ptr<mcp_http_server::implementation> _server;
  beast::flat_buffer _buffer;
  std::optional<http::request_parser<http::string_body>> _parser;
  http_response _response;
  bool _closed = false;
};

void mcp_http_server::implementation::do_accept() {
  if (is_stopped() || !acceptor.is_open()) return;

  std::shared_ptr<implementation> self = shared_from_this();
  acceptor.async_accept(
      asio::make_strand(io_context),
      [self](beast::error_code error_code, asio::ip::tcp::socket socket) {
        if (error_code == asio::error::operation_aborted ||
            !self->acceptor.is_open()) {
          return;
        }

        if (!error_code) {
          auto new_session =
              std::make_shared<http_session>(std::move(socket), self);
          bool registered = false;
          {
            std::lock_guard<std::mutex> lock(self->state_mutex);
            if (!self->stopped) {
              self->active_sessions.emplace(new_session.get(), new_session);
              registered = true;
            }
          }
          if (!registered) return;
          new_session->start();
        } else {
          LOG(WARNING) << "MCP HTTP accept error: " << error_code.message();
        }

        if (!self->is_stopped() && self->acceptor.is_open()) self->do_accept();
      });
}

void mcp_http_server::implementation::stop() {
  std::vector<std::shared_ptr<http_session>> sessions_to_close;
  bool initiate_shutdown = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex);
    if (!stopped) {
      stopped = true;
      initiate_shutdown = true;
      sessions_to_close.reserve(active_sessions.size());
      for (const auto& [raw_session, weak_session] : active_sessions) {
        if (std::shared_ptr<http_session> active_session =
                weak_session.lock()) {
          sessions_to_close.push_back(std::move(active_session));
        }
      }
      active_sessions.clear();
    }
  }

  if (initiate_shutdown) {
    std::shared_ptr<implementation> self = shared_from_this();
    asio::post(acceptor.get_executor(), [self]() {
      beast::error_code ignore_error;
      self->acceptor.close(ignore_error);
    });
    for (const std::shared_ptr<http_session>& active_session :
         sessions_to_close) {
      active_session->close();
    }
  }

  // Block all concurrent callers until every worker thread has finished.
  std::call_once(join_once, [this]() { worker_pool.join(); });
}

mcp_http_server::mcp_http_server(
    asio::io_context& io_context,
    const mcp_dispatcher& dispatcher,
    http_server_options options) {
  if (options.worker_threads == 0) {
    throw std::invalid_argument("Worker thread count must be positive.");
  }
  if (options.max_body_bytes == 0) {
    throw std::invalid_argument("Max body bytes must be positive.");
  }
  if (options.request_timeout <= std::chrono::seconds::zero()) {
    throw std::invalid_argument("Request timeout must be positive.");
  }
  _implementation =
      std::make_shared<implementation>(io_context, dispatcher, options);
}

mcp_http_server::~mcp_http_server() {
  stop();
}

void mcp_http_server::start() {
  if (_implementation->started.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  std::shared_ptr<implementation> self = _implementation;
  asio::dispatch(
      self->acceptor.get_executor(), [self]() { self->do_accept(); });
}

void mcp_http_server::stop() {
  _implementation->stop();
}

unsigned short mcp_http_server::bound_port() const {
  return _implementation->bound_port;
}

} // namespace howling::mcp
