# Postgres & Migrations (Creature)

Postgres (`postgres:18-alpine`) stores all trading history, candles, positions,
`market_hours`, and encrypted `auth_tokens` in the named Docker volume
`howling_postgres_data`.

> **Warning:** Never pass `-v` / `--volumes` to `docker compose down` unless
> you intentionally want to wipe the database and Grafana volumes.

- [Interactive `psql` Shell and Quick Queries](#interactive-psql-shell-and-quick-queries)
- [Schema Migrations](#schema-migrations)
- [Taking a Logical Backup (`pg_dump`)](#taking-a-logical-backup-pg_dump)
- [Restoring From a Backup](#restoring-from-a-backup)

## Interactive `psql` Shell and Quick Queries

```bash
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  exec postgres psql -U postgres -d howling
```

Useful read-only checks:

```bash
# Current schema version:
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  exec postgres psql -U postgres -d howling \
  -c "SELECT * FROM howling_version;"

# Recent recorded market hours:
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  exec postgres psql -U postgres -d howling \
  -c "SELECT market_date, market_opened_at, market_closed_at FROM market_hours ORDER BY market_date DESC LIMIT 10;"
```

## Schema Migrations

Migrations live in `services/db/schema/update_*.sql` and are applied
automatically by the `schema_upgrade` container on every `deploy` or stack
start (`depends_on: schema_upgrade: condition: service_completed_successfully`).

Check the last migration run:

```bash
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  logs schema_upgrade
```

## Taking a Logical Backup (`pg_dump`)

```bash
mkdir -p ~/backups/howling
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  exec -T postgres pg_dump -U postgres -d howling -Fc \
  > ~/backups/howling/howling-$(date -u +%Y%m%dT%H%M%SZ).dump
```

## Restoring From a Backup

Stop services that write to Postgres before restoring, then restart the stack:

```bash
cd ~/work/howling-trader/infrastructure
docker compose -f docker-compose.yml stop \
  auth_service simulation_service reader_mcp grafana
docker compose -f docker-compose.yml exec -T postgres \
  pg_restore -U postgres -d howling --clean --if-exists \
  < ~/backups/howling/<backup-file>.dump
docker compose -f docker-compose.yml up -d
```
