# Schwab OAuth Refresh (Creature)

Schwab refresh tokens expire after 7 days. The scheduled auth refresh jobs
verify and rotate the stored token and send Telegram reminders when human
re-authentication is needed.

- [Normal Re-Auth Flow (via Telegram)](#normal-re-auth-flow-via-telegram)
- [Verify Token Refresh Succeeded](#verify-token-refresh-succeeded)
- [If `/refresh` Does Not Respond](#if-refresh-does-not-respond)

## Normal Re-Auth Flow (via Telegram)

1. When `auth_refresh` detects a missing, invalid, or soon-to-expire token
   (within 24h), it sends a Telegram reminder.
2. You can also initiate re-auth at any time by sending `/refresh` to the bot
   in your configured Telegram chat (send `/help` to list bot commands).
3. `auth_service` generates a fresh notice token, saves it to Postgres, and
   replies with a Schwab authorize link pointing back to
   `https://den.lupine.farm/schwab/oauth-callback`.
4. Open the link, sign in to Schwab, and approve access.
5. The standalone `den-gateway` Caddy reverse proxy (managed in `den-infra`)
   forwards the callback over the shared `proxy` Docker network to
   `auth_service` (`howling-auth:8080`), which exchanges the authorization code,
   encrypts the new refresh token via OpenBao Transit, stores it in Postgres
   with a 7-day `expires_at`, and sends a Telegram confirmation.

## Verify Token Refresh Succeeded

Run an immediate check via `systemd` and inspect the output:

```bash
systemctl --user start howling-auth-refresh-evening.service
journalctl --user -u howling-auth-refresh-evening.service -n 50 --no-pager
```

You can also inspect the token metadata (never plaintext) in Postgres:

```bash
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  exec postgres psql -U postgres -d howling \
  -c "SELECT service, updated_at, expires_at FROM auth_tokens;"
```

## If `/refresh` Does Not Respond

1. Verify `auth_service` and the standalone `den-gateway` (in `den-infra`) are
   healthy:
   ```bash
   docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml ps
   systemctl --user status den-gateway.service
   ```
2. Check `auth_service` logs for Telegram polling or TLS errors:
   ```bash
   docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
     logs --tail 50 auth_service
   ```
3. Confirm you are messaging from the exact `TELEGRAM_CHAT_ID` configured in
   `infrastructure/.env` (messages from other chat IDs are dropped and logged
   as warnings).
