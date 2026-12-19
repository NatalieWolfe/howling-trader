# Howling Trader Playbooks

Operational runbooks for running, deploying, and troubleshooting
`howling-trader`. Playbooks are split by audience so operator actions and
agent-safe procedures stay clearly separated.

## Creature Playbooks (Operator)

Procedures intended for the human/wolf operator with host access (`systemd`,
Docker Compose lifecycle, secrets, and production deployments):

- [Initial Host Setup](creature/initial-setup.md) — First-time `.env` setup,
  OpenBao bootstrap, `loginctl` linger, and installing user `systemd` units and
  timers.
- [Deploy & Update](creature/deploy-and-update.md) — Routine `git pull`, image
  rebuilds, OpenBao reconciliation, `daemon-reload`, and rollback.
- [Systemd Operations](creature/systemd-operations.md) — Managing
  `howling-stack.service`, inspecting timers/logs, and triggering manual runs.
- [Schwab OAuth Refresh](creature/schwab-oauth-refresh.md) — Handling evening
  and morning auth reminders, `/refresh` via Telegram, and verifying token
  state.
- [OpenBao Secrets & Recovery](creature/openbao-secrets-and-recovery.md) —
  Backing up `init.json`/`static.key`, rotating KV secrets and AppRole
  credentials, and restoring the Transit key.
- [Postgres & Migrations](creature/postgres-and-migrations.md) — Inspecting
  tables, verifying `schema_upgrade`, and taking or restoring SQL backups.
- [Troubleshooting](creature/troubleshooting.md) — Diagnosing failure alerts,
  unhealthy containers, TLS/CA/PKI errors, Telegram bot issues, and holiday
  skips.

## Agent Playbooks

Procedures and guardrails for AI coding agents working in this repository
(strictly read-only against production; never touching host `systemd`):

- [Local Dev & Testing](agent/local-dev-and-testing.md) — Bazel build/test,
  formatting, shell/Compose/systemd validation, and workspace hygiene.
- [Diagnosing Production Issues](agent/diagnosing-production.md) — Read-only
  inspection commands, secret-handling guardrails, and ephemeral container
  checks.
- [Adding a Service or Secret](agent/adding-a-service-or-secret.md) — Wiring
  OCI packaging, OpenBao HCL policies/AppRoles, Compose mounts, and timers.
- [Using MCP Servers](agent/using-mcp-servers.md) — Querying
  `howling-reader-mcp` tools/resources, checking health, client config, and
  running MCP test suites.
