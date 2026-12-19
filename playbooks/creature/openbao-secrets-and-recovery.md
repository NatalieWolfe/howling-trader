# OpenBao Secrets & Recovery (Creature)

Persistent OpenBao runs in Raft integrated storage mode using a static 32-byte
AES-256-GCM auto-unseal key (`infrastructure/bao/config.hcl`). All runtime
material lives under `infrastructure/secrets/bao/` (gitignored, mode `0700`).

- [Critical Files to Back Up](#critical-files-to-back-up)
- [Rotating KV Secrets (Schwab and Telegram)](#rotating-kv-secrets-schwab-and-telegram)
- [Rotating AppRole Credentials](#rotating-approle-credentials)
- [Exporting the Transit Encryption Key](#exporting-the-transit-encryption-key)
- [Rebuilding OpenBao From Scratch](#rebuilding-openbao-from-scratch)

## Critical Files to Back Up

| File | Purpose |
|---|---|
| `infrastructure/secrets/bao/unseal/static.key` | 32-byte static auto-unseal key required to decrypt Raft data on startup. |
| `infrastructure/secrets/bao/init.json` | Initial `root_token` and `recovery_keys_b64` used by `bao-bootstrap.sh`. |
| `infrastructure/.env` | Source credentials (Schwab, Telegram, Namecheap, optional `BAO_BACKUP_KEY`). |

Store copies of `static.key` and `init.json` in your password manager. If you
prefer not to leave `init.json` on disk, delete it after saving the root token
and pass `BAO_ROOT_TOKEN=...` whenever running `bao-bootstrap.sh` or `deploy`.

## Rotating KV Secrets (Schwab and Telegram)

1. Update the value in `infrastructure/.env`.
2. Re-run bootstrap to push the updated secret into OpenBao KV v2:
   ```bash
   cd ~/work/howling-trader/infrastructure
   ./bao-bootstrap.sh
   ```
3. Restart long-running services that read secrets at startup:
   ```bash
   docker compose -f docker-compose.yml restart auth_service
   ```

## Rotating AppRole Credentials

Short-lived OpenBao session tokens (`token_ttl=1h`, `token_max_ttl=24h`) are
renewed and re-issued automatically in the background by `bao_client`. However,
AppRole `secret_id` credentials are configured with `secret_id_ttl=0` (no
expiration) and do **not** rotate automatically on a schedule—this manual
procedure is currently the only time they are rotated.

`bao-bootstrap.sh` only re-issues a service's `role_id`/`secret_id` when the
files are missing, empty, or rejected by OpenBao. To force rotation for a
service (e.g., `auth_service`):

```bash
cd ~/work/howling-trader/infrastructure
rm -f secrets/bao/roles/auth_service/secret_id
./bao-bootstrap.sh
docker compose -f docker-compose.yml restart auth_service
```

## Exporting the Transit Encryption Key

To make a portable backup of `transit/keys/default` (used to encrypt
`auth_tokens` in Postgres), first ensure the key is exportable/backup-capable
or export via `bao`:

```bash
cd ~/work/howling-trader/infrastructure
ROOT_TOKEN="$(jq -r '.root_token' secrets/bao/init.json)"
docker compose -f docker-compose.yml exec -T -e BAO_TOKEN="${ROOT_TOKEN}" \
  bao bao read -field=backup transit/backup/default
```

Store the output in `BAO_BACKUP_KEY` inside `infrastructure/.env` if you ever
need to rebuild OpenBao from scratch without invalidating stored DB tokens.

## Rebuilding OpenBao From Scratch

If Raft storage is corrupted or `static.key` is lost:

```bash
cd ~/work/howling-trader/infrastructure
docker compose -f docker-compose.yml stop bao
rm -rf secrets/bao/data secrets/bao/unseal secrets/bao/init.json secrets/bao/roles
./bao-bootstrap.sh
docker compose -f docker-compose.yml restart auth_service simulation_service
```

If `BAO_BACKUP_KEY` was not set, send `/refresh` in Telegram afterward to write
a fresh Schwab refresh token under the new Transit key.
