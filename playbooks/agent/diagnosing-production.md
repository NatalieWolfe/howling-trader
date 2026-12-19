# Diagnosing Production Issues (Agent)

Read-only diagnostic workflow for agents investigating production failures or
alerts reported by the operator.

- [Guardrails](#guardrails)
- [Read-Only Inspection Commands](#read-only-inspection-commands)
- [Testing Container Config Changes Safely](#testing-container-config-changes-safely)
- [Reading Trading Data](#reading-trading-data)

## Guardrails

- **Read-only by default:** inspect container status, logs, health endpoints,
  and read-only MCP/SQL queries only.
- **Do not mutate production:** never run `systemctl`, `loginctl`,
  `docker compose up/down/restart`, `bao-bootstrap.sh`, or write to
  `infrastructure/secrets/` or `infrastructure/.env`.
- **Never print secrets:** do not read or echo `infrastructure/.env`,
  `infrastructure/secrets/bao/init.json`, `static.key`, `role_id`, `secret_id`,
  or Telegram bot token URLs.
- **Fix via PRs:** once root cause is confirmed, propose and open a PR with the
  fix and provide the operator with exact rollout commands.

## Read-Only Inspection Commands

```bash
# Container health and restart counts:
docker ps -a --filter name=howling- --format "table {{.Names}}\t{{.Status}}"

# Recent logs for a failing container:
docker logs howling-auth_service-1 --tail 50
docker logs howling-bao-1 --tail 50
docker logs howling-simulation_service-1 --tail 50

# OpenBao health and PKI CA presence (unauthenticated read-only endpoints):
curl -i -sS http://127.0.0.1:8200/v1/sys/health
curl -i -sS http://127.0.0.1:8200/v1/pki/ca/pem | head -n 10
```

## Testing Container Config Changes Safely

To reproduce a container startup issue without touching production containers
or volumes, run a disposable `--rm` container backed by a temporary directory:

```bash
docker run --rm --entrypoint /bin/bash howling-auth-service:latest \
  -c "ls -la /etc/ssl/certs/ 2>&1"
```

## Reading Trading Data

Prefer the `howling-reader-mcp` tools (`get_candles`, `get_market_data`,
`get_trades`, `get_trading_summary`) when inspecting market or trading results.
