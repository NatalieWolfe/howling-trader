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
