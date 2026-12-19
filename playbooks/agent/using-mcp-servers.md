# Using MCP Servers (Agent)

Guide for agents querying live/historical trading data via `howling-reader-mcp`
and working with the repository's Model Context Protocol (MCP `2025-03-26`,
Streamable HTTP JSON-RPC 2.0) servers.

- [Available MCP Servers](#available-mcp-servers)
- [Querying `howling-reader-mcp`](#querying-howling-reader-mcp)
- [Health Checks and Client Setup](#health-checks-and-client-setup)
- [Testing MCP Targets](#testing-mcp-targets)

## Available MCP Servers

| Server | Package | Endpoint / Status |
|---|---|---|
| `howling-reader-mcp` | `//services/reader_mcp` | Deployed in Compose on loopback: `http://127.0.0.1:8081/mcp` (health: `/status`). Read-only over PostgreSQL. |
| `howling-simulation-mcp` | `//services/simulation/mcp` | Exposes the `simulate` tool over `SimulationService` gRPC (library/dispatcher in progress; not yet a Compose service). |

Prefer `howling-reader-mcp` over ad-hoc `psql` commands whenever inspecting
trading activity, candles, quotes, or schema metadata.

## Querying `howling-reader-mcp`

Start broad, then narrow down to avoid oversized payloads:

1. **Discover active symbols & time bounds:** read resource `howling://symbols`
   (or `howling://schema` / `howling://actions` for enum/table metadata).
2. **Summarize a session or window:** call `get_trading_summary` (defaults to
   the last 24h UTC if `start_time`/`end_time` are omitted; returns per-symbol
   candle counts, trade counts, and separate `buy_notional`/`sell_notional`).
3. **Inspect granular records:** call `get_trades`, `get_candles`, or
   `get_market_data` with explicit time bounds and pagination.

Important input conventions (see `services/reader_mcp/README.md` for full
schemas):
- `symbol` and `action` are case-sensitive uppercase enum names (e.g., `NVDA`,
  `BUY`, `SELL`, `HOLD`).
- Timestamps must be ISO-8601 with an explicit timezone offset (`Z`, `+HH:MM`,
  or `-HH:MM`); all responses return UTC ending in `Z`.
- Paginated tools default to `limit=100` (max `1000`), `offset=0`, and report
  `has_more`.
- Use `bucket_seconds` on `get_candles` (`1..31622400`) when surveying multi-day
  ranges.

## Health Checks and Client Setup

Verify the local `reader_mcp` container is healthy (read-only):

```bash
curl -i -sS http://127.0.0.1:8081/status
docker ps --filter name=howling-reader_mcp --format "table {{.Names}}\t{{.Status}}"
```

To connect a local MCP client (e.g., `~/.gemini/config/mcp_config.json`):

```json
{
  "mcpServers": {
    "howling-reader-mcp": {
      "serverUrl": "http://127.0.0.1:8081/mcp"
    }
  }
}
```

If `http://127.0.0.1:8081/status` fails, inspect `docker logs howling-reader_mcp-1 --tail 50`
and report the issue to the operator rather than restarting containers.

## Testing MCP Targets

```bash
bazel test --nocache_test_results \
  //services/mcp/... \
  //services/reader_mcp/... \
  //services/simulation/mcp/...
```
