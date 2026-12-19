# Local Dev & Testing (Agent)

Standard build, test, and formatting loop for agents making changes to
`howling-trader`.

- [Safe Workspace Hygiene](#safe-workspace-hygiene)
- [Running Tests](#running-tests)
- [Formatting](#formatting)

## Safe Workspace Hygiene

- Work in an isolated branch or worktree when preparing PRs; do not leave
  uncommitted edits on `master`.
- Follow `STYLE_GUIDE.md` (C++23 naming, Doxygen comments on public APIs, brief
  1-line comments on private/internal helpers, DAMP explicit `BUILD` files, and
  80-column wrapping).
- Never deploy to `systemd`, modify `~/.config/systemd/user/`, or restart
  production containers unless explicitly instructed by the operator.

## Running Tests

Run targeted tests during iteration:

```bash
bazel test --nocache_test_results //path/to:target_test
```

Run the full test suite (matching CI's `--config=ci` opt build):

```bash
bazel test --config=ci //...
```

Notes:
- `//services/db:postgres_database_test` and
  `//services/db/reader:postgres_reader_db_test` are `local` tests that spin up
  ephemeral `postgres:16-alpine` Docker containers.
- `//infrastructure:env_file_test` tests the shared `.env` parser in
  `infrastructure/env-file.sh`.
- Validate shell scripts with `bash -n <script>` and Compose changes with
  `docker compose -f infrastructure/docker-compose.yml config -q`.
- Validate `systemd` unit files without installing them:
  ```bash
  systemd-analyze --user verify infrastructure/systemd/*.service \
    infrastructure/systemd/*.timer
  systemd-analyze calendar 'Mon..Thu,Sun *-*-* 20:00:00 America/Los_Angeles'
  ```

## Formatting

Format modified C++ files before committing:

```bash
clang-format -i path/to/file.h path/to/file.cc
clang-format --dry-run --Werror path/to/file.h path/to/file.cc
```

CI runs `clang-format-20 --dry-run --Werror` over all `*.cc` and `*.h` files.
