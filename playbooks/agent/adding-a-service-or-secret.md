# Adding a Service or Secret (Agent)

Checklist for agents adding a new containerized service, scheduled job, or
OpenBao secret/policy to `howling-trader`.

- [1. Package the OCI Image](#1-package-the-oci-image)
- [2. Wire OpenBao Policy and AppRole](#2-wire-openbao-policy-and-approle)
- [3. Configure Docker Compose](#3-configure-docker-compose)
- [4. Add `systemd` Units (If Scheduled)](#4-add-systemd-units-if-scheduled)
- [5. Update Playbooks](#5-update-playbooks)

## 1. Package the OCI Image

In the service's `BUILD` file, define a `package_binary` target from
`//infrastructure:containers.bzl` with `visibility = ["//infrastructure:visibility"]`,
then add its `:<name>_image_load` target to `_SERVICE_IMAGES` (or `load-images`)
in `infrastructure/BUILD`.

## 2. Wire OpenBao Policy and AppRole

In `infrastructure/bao-bootstrap.sh`:
1. If introducing a new KV secret, document it in `infrastructure/env.example`,
   validate it at the top of `bao-bootstrap.sh`, and write it in
   `seed_kv_secrets()`.
2. Add a least-privilege HCL policy in `write_service_policies()` granting only
   the KV paths, Transit keys, and PKI capabilities the service needs.
3. Add the service name to the `services=(...)` array in
   `provision_approle_credentials()`.

## 3. Configure Docker Compose

In `infrastructure/docker-compose.yml`:
1. Add the service with `restart: unless-stopped` (long-running) or
   `restart: no` + a `profiles:` entry (one-shot scheduled job).
2. Mount its AppRole directory read-only:
   `./secrets/bao/roles/<svc>:/run/bao:ro` and pass
   `--bao_role_id_file=/run/bao/role_id` and
   `--bao_secret_id_file=/run/bao/secret_id`.
3. If the service makes outbound public HTTPS calls (e.g., Schwab, Telegram),
   also mount the host CA bundle:
   ```yaml
   environment:
     SSL_CERT_FILE: /etc/ssl/certs/ca-certificates.crt
   volumes:
     - /etc/ssl/certs/ca-certificates.crt:/etc/ssl/certs/ca-certificates.crt:ro
   ```
4. Add `depends_on` conditions (`postgres`, `bao`, `schema_upgrade`) and a
   `healthcheck` if other services depend on it.

## 4. Add `systemd` Units (If Scheduled)

For scheduled one-shot jobs, add matching `.service` and `.timer` files under
`infrastructure/systemd/` with `OnFailure=howling-alert@%n.service` and
`After=/Wants=howling-stack.service`, and verify them with
`systemd-analyze --user verify` and `systemd-analyze calendar`.

## 5. Update Playbooks

Add any new operator setup or recovery steps to the relevant file under
`playbooks/creature/` and keep `playbooks/index.md` up to date.
