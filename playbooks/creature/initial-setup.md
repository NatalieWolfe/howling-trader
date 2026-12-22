# Initial Host Setup (Creature)

Use this playbook when setting up `howling-trader` on a host for the first time
or migrating from manual runs onto user `systemd` units and timers.

- [Prerequisites](#prerequisites)
- [Configure `infrastructure/.env`](#1-configure-infrastructureenv)
- [Build Images, Bootstrap OpenBao, and Start Core Stack](#2-build-images-bootstrap-openbao-and-start-core-stack)
- [Install and Enable User `systemd` Services and Timers](#3-install-and-enable-user-systemd-services-and-timers)
- [Smoke-Test End-to-End](#4-smoke-test-end-to-end)

## Prerequisites

- Repo checked out at `~/work/howling-trader` (the `systemd` units assume
  `%h/work/howling-trader/infrastructure`).
- Docker (`/usr/bin/docker`) with Compose v2, `bazel`, `jq`, `curl`, and
  `openssl` installed.
- Host CA bundle present at `/etc/ssl/certs/ca-certificates.crt`.
- Shared external Docker network `proxy` created once on the host
  (`docker network create proxy`), with the standalone Caddy reverse proxy
  (`den-gateway.service`) managed in `NatalieWolfe/den-infra` (`services/gateway/`)
  handling TLS and routing for `den.lupine.farm`.

## 1. Configure `infrastructure/.env`

Copy the template and populate all required secrets and executor settings:

```bash
cd ~/work/howling-trader
cp infrastructure/env.example infrastructure/.env
chmod 600 infrastructure/.env
```

Required keys:
- `SCHWAB_API_KEY`, `SCHWAB_API_SECRET`
- `TELEGRAM_BOT_TOKEN`, `TELEGRAM_CHAT_ID`
- `TRADER_STOCKS` (`ALL` or comma-separated symbols), `TRADER_ANALYZER`,
  `TRADER_ACCOUNT`, `TRADER_USE_REAL_MONEY`
- Optional `BAO_BACKUP_KEY` to restore a previously exported Transit key so
  existing encrypted `auth_tokens` rows remain readable.

## 2. Build Images, Bootstrap OpenBao, and Start Core Stack

```bash
cd ~/work/howling-trader
bazel run //infrastructure:deploy
```

This loads all 6 OCI images, runs `infrastructure/bao-bootstrap.sh` (creating
`infrastructure/secrets/bao/` with Raft data, static 32-byte unseal key,
`init.json`, PKI root CA, and per-service AppRole credentials), runs
`schema_upgrade`, and brings up the core Compose services.

Verify every core container is healthy:

```bash
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml ps
```

Back up `infrastructure/secrets/bao/init.json` and
`infrastructure/secrets/bao/unseal/static.key` into your password manager.

## 3. Install and Enable User `systemd` Services and Timers

Enable lingering so user units run across logouts and reboots:

```bash
sudo loginctl enable-linger "$USER"
loginctl show-user "$USER" -p Linger   # expect Linger=yes
```

Symlink the unit files from `infrastructure/systemd/` into
`~/.config/systemd/user/`:

```bash
mkdir -p ~/.config/systemd/user
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-stack.service ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-alert@.service ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-auth-refresh-evening.service ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-auth-refresh-evening.timer ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-auth-refresh-morning.service ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-auth-refresh-morning.timer ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-execute.service ~/.config/systemd/user/
ln -sf ~/work/howling-trader/infrastructure/systemd/howling-execute.timer ~/.config/systemd/user/
```

Reload `systemd` and enable the stack service and all three timers:

```bash
systemctl --user daemon-reload
systemctl --user enable --now howling-stack.service
systemctl --user enable --now howling-auth-refresh-evening.timer
systemctl --user enable --now howling-auth-refresh-morning.timer
systemctl --user enable --now howling-execute.timer
```

## 4. Smoke-Test End-to-End

1. Confirm `howling-stack.service` is `active (exited)` and timers are armed:
   ```bash
   systemctl --user status howling-stack.service
   TZ=America/Los_Angeles systemctl --user list-timers 'howling-*' --all
   ```
2. Send `/help` in Telegram to verify the `auth_service` poller responds.
3. Run a manual auth refresh check:
   ```bash
   systemctl --user start howling-auth-refresh-evening.service
   journalctl --user -u howling-auth-refresh-evening.service -n 50 --no-pager
   ```
4. Optionally test failure alerts:
   ```bash
   systemctl --user start howling-alert@howling-stack.service
   ```
