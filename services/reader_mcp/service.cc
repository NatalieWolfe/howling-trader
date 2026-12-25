#include "services/reader_mcp/service.h"

#include <memory>
#include <string>
#include <string_view>

#include "services/db/reader/reader_db.h"
#include "services/mcp/dispatcher.h"
#include "services/reader_mcp/handlers/actions_resource_handler.h"
#include "services/reader_mcp/handlers/get_candles_handler.h"
#include "services/reader_mcp/handlers/get_market_data_handler.h"
#include "services/reader_mcp/handlers/get_market_hours_handler.h"
#include "services/reader_mcp/handlers/get_trades_handler.h"
#include "services/reader_mcp/handlers/get_trading_summary_handler.h"
#include "services/reader_mcp/handlers/schema_resource_handler.h"
#include "services/reader_mcp/handlers/symbols_resource_handler.h"

namespace howling::reader_mcp {
namespace {

constexpr std::string_view SERVER_INSTRUCTIONS =
    "Read-only interface to the Howling trading PostgreSQL database. Prefer "
    "these tools and resources over direct psql queries for inspecting "
    "trades, candles, or market quotes. Start broad: read howling://symbols "
    "to discover active symbols and time bounds (or howling://actions and "
    "howling://schema for metadata), call get_trading_summary for a session "
    "overview, then drill down with get_trades, get_candles (use "
    "bucket_seconds for multi-day ranges), get_market_data, or "
    "get_market_hours (session open/close and holiday closures). Conventions: "
    "symbol and action are case-sensitive uppercase enum names (e.g. NVDA, "
    "BUY, SELL, HOLD); timestamps require an ISO-8601 timezone offset (Z or "
    "+/-HH:MM); paginated tools default to limit=100 (max 1000) with offset "
    "and has_more.";

} // namespace

reader_mcp_service::reader_mcp_service(reader_db_pool& db_pool)
    : _dispatcher(
          mcp::server_info{
              .name = std::string(SERVER_NAME),
              .version = std::string(SERVER_VERSION),
              .instructions = std::string(SERVER_INSTRUCTIONS)}) {
  _dispatcher.register_tool(std::make_unique<get_candles_handler>(db_pool));
  _dispatcher.register_tool(std::make_unique<get_market_data_handler>(db_pool));
  _dispatcher.register_tool(
      std::make_unique<get_market_hours_handler>(db_pool));
  _dispatcher.register_tool(std::make_unique<get_trades_handler>(db_pool));
  _dispatcher.register_tool(
      std::make_unique<get_trading_summary_handler>(db_pool));

  _dispatcher.register_resource(
      std::make_unique<symbols_resource_handler>(db_pool));
  _dispatcher.register_resource(
      std::make_unique<actions_resource_handler>(db_pool));
  _dispatcher.register_resource(
      std::make_unique<schema_resource_handler>(db_pool));
}

} // namespace howling::reader_mcp
