# Deploy & Update (Creature)

Use this playbook to roll out code, configuration, or unit file changes on the
production host.

- [Routine Deployment](#routine-deployment)
- [Updating Only `infrastructure/.env`](#updating-only-infrastructureenv)
- [Rollback](#rollback)

## Routine Deployment

1. Pull the latest `master`:
   ```bash
   cd ~/work/howling-trader
   git pull --ff-only
   ```
2. Rebuild/load all OCI images, reconcile OpenBao, apply any new DB migrations,
   and recreate changed containers:
   ```bash
   bazel run //infrastructure:deploy
   ```
3. If any file under `infrastructure/systemd/` changed (and units are
   symlinked), reload `systemd`:
   ```bash
   systemctl --user daemon-reload
   ```
4. Verify all core containers are healthy:
   ```bash
   docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml ps
   ```

## Updating Only `infrastructure/.env`

- **Executor flags (`TRADER_*`):** picked up automatically on the next
  `howling-execute.service` run; no restart needed.
- **Schwab/Telegram credentials:** re-run `bao-bootstrap.sh` (or
  `bazel run //infrastructure:deploy`) so OpenBao KV is updated, then restart
  affected services so they re-read secrets at startup:
  ```bash
  cd ~/work/howling-trader/infrastructure
  ./bao-bootstrap.sh
  docker compose -f docker-compose.yml restart auth_service
  ```
- **Namecheap / Caddy credentials:** run `up -d` so Compose picks up the
  updated `.env` environment variables and recreates `gateway`:
  ```bash
  docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
    up -d gateway
  ```

## Rollback

Because `howling-trader` loads images directly into the local Docker daemon
tagged `:latest`, rolling back is a git checkout + redeploy:

```bash
cd ~/work/howling-trader
git checkout <known-good-sha>
bazel run //infrastructure:deploy
```

> **Note:** Database migrations (`services/db/schema/update_*.sql`) are
> forward-only. Check whether the release introduced a schema version bump
> before rolling back across a migration.
