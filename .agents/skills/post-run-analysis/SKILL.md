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

## Helper Scripts

Prefer the bundled scripts under `.agents/skills/post-run-analysis/scripts/`
over writing ad-hoc Python or shell one-liners:

- `.agents/skills/post-run-analysis/scripts/analyze_session.py` (`trades`,
  `candles`, `fills`): Summarizes saved `howling-reader-mcp` JSON payloads
  (round-trip P&L, candle gaps/OHLCV stats, and bid/ask fill quality with
  delta-encoded quote reconstruction).
- `.agents/skills/post-run-analysis/scripts/check_services.sh`: Runs read-only
  container health checks and deduplicated log triage across deployed services.

If you are running on an older branch that does not yet include these scripts,
fall back to the direct `docker` and `curl` commands in Step 5 and manual
inspection of the `howling-reader-mcp` responses.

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
   - Feed saved payloads to `analyze_session.py trades` when computing
     chronological trade summaries or round-trip metrics.

4. **Check price context and fill quality**
   - Call `get_candles` per symbol with `bucket_seconds` (for example `60` or
     `300` for an intraday session, or larger buckets for multi-day windows) to
     keep payloads compact while inspecting trend, volatility, and session
     highs/lows (or summarize via `analyze_session.py candles`).
   - Call `get_market_data` around specific trade timestamps when checking
     bid/ask spread or execution slippage (use `analyze_session.py fills` to
     carry forward delta-encoded quotes automatically).

5. **Inspect service logs for errors and warnings (read-only)**
   - Run `.agents/skills/post-run-analysis/scripts/check_services.sh` when
     available. It reports container status/restarts and deduplicates
     repetitive warnings (such as `telegram_poller.cc:349` polling/reconnect
     errors) while surfacing novel errors.
   - If running direct commands, check container status/restarts with
     `docker ps -a --filter name=howling-` (plus `den-gateway`) and inspect
     logs across the deployed persistent containers: `howling-auth_service-1`,
     `howling-simulation_service-1`, `howling-reader_mcp-1`,
     `howling-schema_upgrade-1`, `howling-postgres-1`, `howling-bao-1`,
     `howling-grafana`, and `den-gateway`.
   - `executor` and `auth_refresh` are ephemeral Compose profile containers
     (`docker compose run --rm`) launched by the operator's user `systemd`
     timers: `howling-execute.service`,
     `howling-auth-refresh-morning.service`, and
     `howling-auth-refresh-evening.service`.
   - When running as an isolated agent user without `systemd-journal` access,
     `journalctl --user` returns `-- No entries --`. Do not probe further;
     report the journal boundary clearly and give the wolf the exact command to
     run directly, e.g.:
     `journalctl --user -u howling-execute.service --since "today" --no-pager`
     (and `-u howling-auth-refresh-morning.service` /
     `-u howling-auth-refresh-evening.service`).
   - Correlate log anomalies with candle/quote gaps or unexpected trade
     behavior, and flag concrete bugs or operational issues that may need
     fixing.

6. **Summarize findings clearly**
   - Report session window (UTC and market hours context), mode (live vs.
     dry-run), per-symbol activity, notable trades or missed opportunities,
     data quality observations (candle/quote gaps), service errors/warnings
     requiring attention, and any follow-up fixes or actions.

## Expected Session Landmarks

Keep these built-in schedule boundaries in mind when interpreting trade timing
and session duration:

- **Executor lifecycle (`infrastructure/systemd/howling-execute.timer`,
  `howling_tools/market_calendar.cc`):** Launches at `09:00 ET` (Mon–Fri) and
  continues collecting market data until `market_closed_at + 1h` (e.g.,
  `17:00 ET` on a normal `16:00 ET` regular close).
- **Trading windows (`data/analyzers/market_hours.h`):**
  `market_hours_analyzer` enforces these default Eastern Time landmarks:
  - **Before `10:00 ET` (`open_hour`):** Opening buffer; emits `HOLD (1.0)` and
    blocks entries.
  - **`10:00–14:00 ET`:** Regular mid-day trading window (`NO_ACTION`).
  - **`14:00–15:00 ET` (`taper_start_hour` to `buy_cutoff_hour`):** Linearly
    tapers buy confidence (`HOLD` ramps from `0.0` to `1.0`).
  - **`15:00–15:30 ET` (`buy_cutoff_hour` to `close_hour`):** Wind-down window;
    emits `HOLD (1.0)` and blocks all new buys.
  - **`15:30 ET` onward (`close_hour`):** Force-liquidates remaining open
    positions (`SELL (1.0)` when holding shares, `HOLD` otherwise).
- **Early closes & holidays:** Call `get_market_hours` on `howling-reader-mcp`
  (once deployed) to confirm early closes and market holidays directly instead
  of assuming a `16:00 ET` close.

## Response Schema & Data Quirks

Exact JSON keys returned by `howling-reader-mcp`
(`services/reader_mcp/handlers/`):

- **`get_trades`:** Top-level `trades[]`, `count`, `limit`, `offset`,
  `has_more`. Each item in `trades[]` contains:
  `executed_at`, `symbol`, `action`, `price`, `quantity`, `confidence`,
  `dry_run`.
- **`get_candles`:** Top-level `symbol`, optional `bucket_seconds` (only when
  requested), `candles[]`, `count`, `limit`, `offset`, `has_more`. Each item in
  `candles[]` contains:
  `symbol`, `opened_at`, `open`, `high`, `low`, `close`, `volume`,
  `duration_us` (candle duration in microseconds, not `duration_seconds`).
- **`get_market_data`:** Top-level `symbol`, `quotes[]`, `count`, `limit`,
  `offset`, `has_more`. Each item in `quotes[]` contains:
  `symbol`, `emitted_at`, `bid`, `bid_lots`, `ask`, `ask_lots`, `last`,
  `last_lots`.
  - **Delta-encoding quirk:** Raw Schwab Level-1 quotes are **delta-encoded**,
    so `0.0` (and `0` lots) means the field was unchanged since the previous
    tick rather than a zero price. Reconstruct top-of-book state by carrying
    forward the latest non-zero values (via `analyze_session.py fills`, or by
    passing `carry_forward: true` once available in `howling-reader-mcp`).
- **`get_trading_summary`:** Top-level `start_time`, `end_time`, `summaries[]`.
  Each item in `summaries[]` contains:
  `symbol`, `total_trades`, `buy_count`, `sell_count`, `hold_count`,
  `buy_quantity`, `sell_quantity`, `buy_notional`, `sell_notional`,
  `dry_run_count`, `live_count`, `avg_confidence`, `first_trade_at`,
  `last_trade_at`, `candle_count`, `open`, `close`, `high`, `low`,
  `total_volume`.

## Input Conventions Quick Reference

- `symbol` and `action` are case-sensitive uppercase enum names (e.g., `NVDA`,
  `AAPL`, `AMD`, `MU`, `RIVN`; `BUY`, `SELL`, `HOLD`).
- Timestamps must be ISO-8601 with an explicit timezone offset (`Z`, `+HH:MM`,
  or `-HH:MM`). All responses return UTC timestamps ending in `Z`.
- Paginated tools default to `limit=100` (max `1000`), `offset=0`, and report
  `has_more`.
- See `playbooks/agent/using-mcp-servers.md` and
  `services/reader_mcp/README.md` for full tool schemas and troubleshooting.
