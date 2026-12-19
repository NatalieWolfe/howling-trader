# Systemd Operations (Creature)

Day-to-day commands for inspecting and controlling the user `systemd` services
and timers installed under `~/.config/systemd/user/`.

- [Unit Overview](#unit-overview)
- [Check Status and Schedules](#check-status-and-schedules)
- [View Logs](#view-logs)
- [Manual Runs and Lifecycle Control](#manual-runs-and-lifecycle-control)
- [Pausing Automated Trading](#pausing-automated-trading)

## Unit Overview

| Unit | Role | Schedule / Behavior |
|---|---|---|
| `howling-stack.service` | Core Docker Compose stack | Starts at boot; `active (exited)` is healthy (`Type=oneshot` + `RemainAfterExit=yes`). |
| `howling-auth-refresh-evening.timer` | Evening auth check | Sun–Thu 20:00 `America/Los_Angeles` (`Persistent=true`). |
| `howling-auth-refresh-morning.timer` | Morning urgent auth check | Mon–Fri 08:30 `America/New_York` (`AUTH_REFRESH_URGENT=true`). |
| `howling-execute.timer` | Trading session | Mon–Fri 09:00 `America/New_York`; exits early on holidays and 15 min before market close. |
| `howling-alert@.service` | Failure notifier | Triggered via `OnFailure=howling-alert@%n.service`; sends recent journal logs to Telegram. |

## Check Status and Schedules

```bash
systemctl --user status howling-stack.service
TZ=America/Los_Angeles systemctl --user list-timers 'howling-*' --all
```

> **Note:** Without `TZ=...`, `list-timers` uses the host timezone (UTC), so
> Sunday 20:00 PST displays as Monday `04:00 UTC`.

## View Logs

```bash
# Follow live trading session logs:
journalctl --user -u howling-execute.service -f

# Inspect recent auth refresh runs:
journalctl --user -u howling-auth-refresh-evening.service -n 50 --no-pager
journalctl --user -u howling-auth-refresh-morning.service -n 50 --no-pager

# Inspect core container logs directly:
docker compose -f ~/work/howling-trader/infrastructure/docker-compose.yml \
  logs -f auth_service
```

## Manual Runs and Lifecycle Control

```bash
# Run an ad-hoc auth check:
systemctl --user start howling-auth-refresh-evening.service

# Run an ad-hoc trading session:
systemctl --user start howling-execute.service

# Stop an in-progress trading session cleanly (sends SIGTERM):
systemctl --user stop howling-execute.service

# Stop or restart the core Compose stack (preserves named Docker volumes):
systemctl --user stop howling-stack.service
systemctl --user restart howling-stack.service
```

## Pausing Automated Trading

Disable the execute timer without stopping the core stack or auth checks:

```bash
systemctl --user disable --now howling-execute.timer
```

Re-enable when ready:

```bash
systemctl --user enable --now howling-execute.timer
```
