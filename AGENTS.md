# Howling Trader — Agent Repository Guide

`howling-trader` is a C++23 algorithmic trading system built with Bazel `9.3.3`
(`.bazelversion`), Bzlmod (`MODULE.bazel`, `MODULE.bazel.lock`), and BoringSSL
(`.bazelrc`).

Before editing code, scripts, `BUILD` files, or Markdown docs, follow
`STYLE_GUIDE.md` (symlinked at `.gemini/styleguide.md`) and `.clang-format`
for C++23 naming, Doxygen comments, includes, Bazel conventions, and 80-column
line wrapping. See `playbooks/index.md` (especially `playbooks/agent/`) for
operational and diagnostic runbooks.

## Querying Trading Data

- **Always use `howling-reader-mcp` first** for post-run analysis and any
  read-only inspection of trades, candles, market quotes, or trading summaries.
- **Do not run ad-hoc `psql` or `docker exec ... postgres` queries** when
  `howling-reader-mcp` can answer the question. Only fall back to direct
  read-only SQL if `howling-reader-mcp` is unavailable or lacks a required
  field, and note the gap in your report.
- **Recommended query flow** (see `playbooks/agent/using-mcp-servers.md` for
  health checks and full details):
  1. Read resource `howling://symbols` (active symbols, min/max timestamps,
     trade counts), or `howling://actions` / `howling://schema` for metadata.
  2. Call `get_trading_summary` for a session/window overview (defaults to the
     last 24h UTC if `start_time`/`end_time` are omitted).
  3. Drill down with `get_trades`, `get_candles` (use `bucket_seconds` for
     multi-day ranges), or `get_market_data`.
- **Input conventions**: `symbol` and `action` are case-sensitive uppercase
  enum names (`NVDA`, `BUY`, `SELL`, `HOLD`); timestamps require an explicit
  ISO-8601 timezone offset (`Z`, `+HH:MM`, or `-HH:MM`); paginated tools
  default to `limit=100` (max `1000`), `offset=0`, and report `has_more`.

## Build, Test & Format

- **Full test suite**: `bazel test //...` (CI runs
  `bazel test --config=ci //...` with `--compilation_mode=opt`).
- **Docker-backed test**: `//services/db:postgres_database_test`
  (`services/db/run_postgres_database_test.sh`) is `local` and spawns a
  `postgres:16-alpine` Docker container.
- **Scheduler script test**: `//:schedule_trade_test` (root `BUILD`) tests
  `schedule_trade.sh` via `schedule_trade_test.sh`.
- **Formatting** (`.github/workflows/ci.yml`):
  `find . -name "*.cc" -o -name "*.h" |
  xargs -r clang-format-20 --dry-run --Werror`.
- **Local stack**: `bazel run //infrastructure:services-up`,
  `//infrastructure:auth-refresh`, `//infrastructure:local-up`,
  `//infrastructure:local-restart`, `//infrastructure:local-down`.

## Key Entrypoints

- **`howling_tools/` binaries**: `execute.cc` (`:execute`, OCI `:execute_image`
  — live/headless trader), `evaluate.cc` (backtester over `data/history/` or
  DB), `visualize.cc` (terminal candle/decision viewer), `fetch.cc` (historical
  data downloader).
- **`services/` binaries**: `oauth/server.cc` (OAuth gRPC+HTTP server + Telegram
  alerts), `oauth/auth_refresh.cc` (token refresher), `reader_mcp/server.cc`
  (`howling-reader-mcp` read-only trading DB MCP server),
  `simulation/server.cc` (`SimulationService` gRPC server),
  `db/schema_upgrade.cc` (database schema migrator).
- **Scripts & Compose**: `schedule_trade.sh` (market-open orchestrator invoking
  `services-up`, `auth-refresh`, `execute`), `fetch.sh` (batch wrapper around
  `bazel-bin/howling_tools/fetch`), `infrastructure/docker-compose.yml` (full
  container stack).

## Repository Layout

- **`api/` & `api/schwab/`**: Broker/market-data clients — `alpaca.{h,cc}`,
  `schwab.{h,cc}`, and Schwab `configuration`, `connect`, `oauth`, `utils`.
- **`data/`**: Core `.proto` schemas (`account`, `analyzer`, `candle`, `market`,
  `stock`, `trade`), aggregation/loaders (`aggregate`, `analyzer`,
  `analyzer_utils`, `load_analyzer`, `utilities`, `wilder_rma`), 14 strategy
  analyzers under **`data/analyzers/`** (`atr`, `bollinger`, `cmf`,
  `ema_ribbon`, `gap_momentum`, `howling`, `macd`, `market_hours`, `noop`,
  `pivot_points`, `profit`, `rsi`, `vwap`, `zig_zag`), and `.textproto` candle
  fixtures in **`data/history/`** (`AAPL`, `AMD`, `INTC`, `MU`, `NVDA`, `RIVN`).
- **`trading/`**: Execution and portfolio tracking (`executor`, `trading_state`,
  `metrics`, `pricing`).
- **`howling_tools/`**: Trading/evaluation CLI binaries and `session_shutdown`.
- **`services/`**: Shared interfaces (`service_base.h`, `database.h`,
  `security.h`, `candle_storage.h`), `authenticate`, `market_watch`, mocks;
  **`registry/`** (type-indexed service locator); **`db/` & `db/schema/`**
  (`postgres_database`, `sqlite_database`, `schema_upgrade`, SQL `full.sql`,
  `update_2.sql`–`update_5.sql`); **`oauth/` & `oauth/proto/`**
  (`auth_service.proto`, gRPC/HTTP OAuth, Telegram);
  **`simulation/` & `proto/`** (`simulation_service.proto`); **`security/`**
  (OpenBao KV/Transit/PKI `bao_client`); **`mcp/` & `reader_mcp/`** (MCP
  `2025-03-26` JSON-RPC 2.0 `http_server`, `dispatcher`, tool/resource
  handlers, and the read-only `howling-reader-mcp` server).
- **`infrastructure/` & `grafana/`**: `docker-compose.yml`, `env.example`,
  `containers.bzl`, `multirun.bzl`, `local-*.sh`; `grafana/` provisioning YAML
  and `dashboards/candlestick.json`.
- **Foundation & config**: `cli/` (ANSI terminal printing), `containers/`
  (`buffered_stream`, `circular_buffer`, `resource_pool`, `vector`),
  `environment/` (`init`, `configuration`, `runfiles`), `files/` (filesystem
  helpers), `functional/` (`retry`), `logs/` & `logs/testing/` (`stdout_sink`,
  `json_sink`, `log_capture`), `net/` (Boost.Asio/Beast TLS HTTP, `gzip`,
  `url.h`, `test_tls_cert`), `signaling/` (`cancellation`, `signal_handler`),
  `strings/` (`format`, `json`, `parse`, `trim`), `time/` (`conversion`,
  `market_time`, `thread_safe`, `wait`), `patches/` (`postgres.BUILD`,
  `postgres_boringssl.patch`, `openssl_as_boringssl/`), `.github/`
  (`workflows/ci.yml`), `.gemini/` (`styleguide.md`), `.vscode/`
  (`c_cpp_properties.json`, `settings.json`).
