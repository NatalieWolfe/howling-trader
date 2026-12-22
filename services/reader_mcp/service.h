#pragma once

#include <string_view>

#include "services/db/reader/reader_db.h"
#include "services/mcp/dispatcher.h"

namespace howling::reader_mcp {

inline constexpr std::string_view SERVER_NAME = "howling-reader-mcp";
inline constexpr std::string_view SERVER_VERSION = "1.0.0";
inline constexpr std::string_view SERVER_INSTRUCTIONS =
    "Read-only interface to the Howling trading PostgreSQL database. Prefer "
    "these tools and resources over direct psql queries for post-run analysis "
    "and inspecting trades, candles, or market quotes. Start broad: read "
    "howling://symbols to discover active symbols and time bounds (or "
    "howling://actions and howling://schema for metadata), call "
    "get_trading_summary for a session overview, then drill down with "
    "get_trades, get_candles (use bucket_seconds for multi-day ranges), or "
    "get_market_data. Conventions: symbol and action are case-sensitive "
    "uppercase enum names (e.g. NVDA, BUY, SELL, HOLD); timestamps require an "
    "ISO-8601 timezone offset (Z or +/-HH:MM); paginated tools default to "
    "limit=100 (max 1000) with offset and has_more.";

/**
 * @brief Owns the MCP dispatcher and registers all read-only trading database
 * tools and resources.
 *
 * Thread safety: Thread-safe after construction. All registered handlers are
 * thread-safe and share the injected `reader_db_pool`.
 */
class reader_mcp_service {
public:
  /**
   * @brief Constructs the service and registers all reader tools and resources.
   *
   * @param db_pool
   *  Thread-safe pool of read-only database connections. Must outlive this
   *  service instance.
   */
  explicit reader_mcp_service(reader_db_pool& db_pool);

  reader_mcp_service(const reader_mcp_service&) = delete;
  reader_mcp_service& operator=(const reader_mcp_service&) = delete;

  /**
   * @brief Returns the configured MCP JSON-RPC dispatcher.
   */
  [[nodiscard]] const mcp::mcp_dispatcher& dispatcher() const noexcept {
    return _dispatcher;
  }

  /**
   * @brief Dispatches a raw JSON-RPC 2.0 request payload.
   */
  [[nodiscard]] mcp::dispatch_result dispatch(std::string_view raw_json) const {
    return _dispatcher.dispatch(raw_json);
  }

private:
  mcp::mcp_dispatcher _dispatcher;
};

} // namespace howling::reader_mcp
