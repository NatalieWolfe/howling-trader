---
name: post-run-analysis
description: >-
  MCP-first workflow for post-run trading analysis, session reviews, and
  read-only inspection of live or dry-run trades, OHLCV candles, and market
  quotes in howling-trader. Use this skill whenever analyzing a completed or
  in-progress trading run, reviewing session performance, or inspecting trade
  and market data.
---

# Post-Run Trading Analysis

Perform post-run analysis using the read-only `howling-reader-mcp` server
rather than direct `psql` queries.

## Rules & Guardrails

- **Use `howling-reader-mcp` for all trading/market data queries.** Do not run
  `psql` or `docker exec ... postgres` when the MCP server can answer the
  question.
- **Document any fallback.** Only fall back to read-only SQL if
  `howling-reader-mcp` is unavailable or genuinely lacks a required field, and
  explicitly note the missing capability in your report so it can be added to
  `//services/reader_mcp`.
- **Stay strictly read-only.** Never restart or mutate production containers,
  `systemd` units, database state, or secrets. If `howling-reader-mcp` is down,
  check `curl -i -sS http://127.0.0.1:8081/status` and
  `docker logs howling-reader_mcp-1 --tail 50` and report the failure to the
  wolf.

## Step-by-Step Workflow

Work broad-to-narrow so responses stay concise and focused:

1. **Discover active symbols and data bounds**
   - Read MCP resource `howling://symbols` on `howling-reader-mcp` to see
     available symbols, per-symbol `min`/`max` timestamps across candles,
     market quotes, and trades, and exact trade counts.
   - Read `howling://actions` or `howling://schema` if you need enum or table
     definitions.

2. **Get the session overview**
   - Call `get_trading_summary` on `howling-reader-mcp` for the target session
     window (`start_time` and `end_time` in ISO-8601 with an explicit timezone
     offset, e.g., `2026-04-15T13:30:00Z` to `2026-04-15T20:00:00Z`).
   - Pass `dry_run: true` or `dry_run: false` when isolating paper/dry-run vs.
     live execution.
   - Review per-symbol candle counts, trade counts, and separate
     `buy_notional` / `sell_notional` totals (including zero-trade symbols that
     recorded candles).

3. **Inspect executed trades**
   - Call `get_trades` with the session's `start_time`/`end_time` (and optional
     `symbol`, `action`, `dry_run`).
   - Use `order: "asc"` for chronological replay of entries and exits.
   - Paginate with `offset` when `has_more` is `true` (max `limit` is `1000`).

4. **Check price context and fill quality**
   - Call `get_candles` per symbol with `bucket_seconds` (for example `60` or
     `300` for an intraday session, or larger buckets for multi-day windows) to
     keep payloads compact while inspecting trend, volatility, and session
     highs/lows.
   - Call `get_market_data` around specific trade timestamps when checking
     bid/ask spread or execution slippage.

5. **Inspect service logs for errors and warnings (read-only)**
   - Check container status/restarts (`docker ps -a --filter name=howling-`)
     and scan logs from the run across services (`executor`, `auth_service`,
     `auth_refresh`, `reader_mcp`, `simulation_service`, `gateway`, `bao`,
     `postgres`) for errors, warnings, reconnects, failed requests, or
     unexpected shutdowns.
   - Correlate log anomalies with candle/quote gaps or unexpected trade
     behavior, and flag concrete bugs or operational issues that may need
     fixing.

6. **Summarize findings clearly**
   - Report session window (UTC and market hours context), mode (live vs.
     dry-run), per-symbol activity, notable trades or missed opportunities,
     data quality observations (candle/quote gaps), service errors/warnings
     requiring attention, and any follow-up fixes or actions.

## Input Conventions Quick Reference

- `symbol` and `action` are case-sensitive uppercase enum names (e.g., `NVDA`,
  `AAPL`, `AMD`, `MU`, `RIVN`; `BUY`, `SELL`, `HOLD`).
- Timestamps must be ISO-8601 with an explicit timezone offset (`Z`, `+HH:MM`,
  or `-HH:MM`). All responses return UTC timestamps ending in `Z`.
- Paginated tools default to `limit=100` (max `1000`), `offset=0`, and report
  `has_more`.
- See `playbooks/agent/using-mcp-servers.md` and
  `services/reader_mcp/README.md` for full tool schemas and troubleshooting.
