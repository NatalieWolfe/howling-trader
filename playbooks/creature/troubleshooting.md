# Troubleshooting (Creature)

Quick diagnostic checklist when a Telegram failure alert fires or a service
behaves unexpectedly.

1. [Received a Telegram `OnFailure` Alert](#1-received-a-telegram-onfailure-alert)
2. [OpenBao Fails to Start or Stay Healthy](#2-openbao-fails-to-start-or-stay-healthy)
3. [`auth_service` or `simulation_service` Crash-Looping on Startup](#3-auth_service-or-simulation_service-crash-looping-on-startup)
4. [`CERTIFICATE_VERIFY_FAILED` on Telegram or Schwab Calls](#4-certificate_verify_failed-on-telegram-or-schwab-calls)
5. [Executor Exited Immediately](#5-executor-exited-immediately)
6. [Timers Did Not Fire While Logged Out](#6-timers-did-not-fire-while-logged-out)

## 1. Received a Telegram `OnFailure` Alert

The alert message names the failed unit and includes the last 40 journal lines.
Pull the full journal for that unit:

```bash
journalctl --user -u <unit-name> -n 200 --no-pager
```

Then check container health across the Compose stack:

```bash
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml ps -a
```

## 2. OpenBao Fails to Start or Stay Healthy

Inspect `howling-bao-1` logs:

```bash
docker logs howling-bao-1 --tail 50
```

Common causes:
- **`chown: /openbao/file: Operation not permitted`**: ensure `SKIP_CHOWN: "true"`
  is set on `bao` in `infrastructure/docker-compose.yml` and that
  `infrastructure/secrets/bao/data` is owned by your user (`BAO_UID`/`BAO_GID`).
- **Sealed / uninitialized**: verify `infrastructure/secrets/bao/unseal/static.key`
  exists (exact 32 bytes, mode `0600`) and re-run
  `~/work/howling-trader/infrastructure/bao-bootstrap.sh`.

## 3. `auth_service` or `simulation_service` Crash-Looping on Startup

```bash
docker logs howling-auth_service-1 --tail 50
docker logs howling-simulation_service-1 --tail 50
```

Common causes:
- **`no default issuer currently configured`**: the internal PKI root CA was
  not generated. Re-run `~/work/howling-trader/infrastructure/bao-bootstrap.sh`
  and verify `curl -sS http://127.0.0.1:8200/v1/pki/ca/pem` returns a PEM block.
- **AppRole login rejected**: rotate the service's credentials per
  [OpenBao Secrets & Recovery](openbao-secrets-and-recovery.md).
- **`https://den.lupine.farm` returns `502`/`503`**: reverse proxying and TLS
  are managed by the standalone `den-gateway` service in `den-infra`. Confirm
  `den-gateway` is healthy (`systemctl --user status den-gateway.service`) and
  that `howling-auth` / `howling-grafana` are healthy and attached to the shared
  `proxy` Docker network (`docker network inspect proxy`).

## 4. `CERTIFICATE_VERIFY_FAILED` on Telegram or Schwab Calls

Outbound TLS clients (`auth_service`, `auth_refresh`, `executor`) rely on the
mounted host CA bundle (`/etc/ssl/certs/ca-certificates.crt`) and
`SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt` in `docker-compose.yml`.

Verify the host bundle exists and is mounted inside the container:

```bash
ls -la /etc/ssl/certs/ca-certificates.crt
docker exec howling-auth_service-1 ls -la /etc/ssl/certs/ca-certificates.crt
```

## 5. Executor Exited Immediately

Check `journalctl --user -u howling-execute.service -n 100 --no-pager`:
- **"Equity market is closed on YYYY-MM-DD; exiting."** — expected on US market
  holidays and weekends.
- **"Current time is already past the session shutdown deadline..."** — expected
  if manually triggered within 15 minutes of (or after) market close.
- **Auth / 401 error from Schwab** — follow
  [Schwab OAuth Refresh](schwab-oauth-refresh.md).
- **Empty `--stocks` or missing `--account`** — check `TRADER_STOCKS` and
  `TRADER_ACCOUNT` in `infrastructure/.env`.

## 6. Timers Did Not Fire While Logged Out

Confirm user lingering is enabled and the timers are active:

```bash
loginctl show-user "$USER" -p Linger
systemctl --user list-timers 'howling-*' --all
```
