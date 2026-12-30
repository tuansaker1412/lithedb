# Repository Guidelines

Guidance for contributors and AI agents working on `lithedb`, a cross-platform desktop database client (PostgreSQL, MySQL, SQLite) with a Qt 6 Widgets frontend and a shared Rust core.

## Read First

- Read `lithedb-docs/docs/CODEBASE.md` before starting any task. It is the entry point to the other docs.
- All plans, reports, and guides go in `lithedb-docs/docs/`. Only `README.md`, `CHANGELOG.md`, and this file live at the repo root.
- `lithedb-docs/` is a separate git repository, ignored by this one. It may be missing from a fresh clone, and changes there are committed separately.

## Project Structure & Module Organization

```
apps/lithedb-qt/              # Production frontend (Qt 6 Widgets, C++17)
├── CMakeLists.txt            # Source list, install rules, CPack config
├── src/
│   ├── mainwindow.*          # Shell and composition root only
│   ├── mainwindow/           # Action flow and bridge calls: chrome, connections, schema, query, editor, table, data, shared
│   ├── components/           # Views: query/, sidebar/, table/, welcome page, notice bar
│   ├── dialogs/              # About, preferences, shortcuts, databases, schema changes, SQL preview, filters, import/export
│   ├── models/               # Shared models, roles, and tab state
│   ├── bridge_client.*       # Persistent IPC client for the bridge daemon
│   ├── bridge_utils.*        # Bridge binary lookup
│   ├── icons.*               # The icons of the app, drawn in code
│   ├── ui_helpers.*          # Standard buttons, bars and empty states
│   └── theme.*               # Theme tokens (theme.cpp) and stylesheet (theme.qss)
└── packaging/                # linux/, macos/, windows/
crates/
├── lithedb-core/             # Shared Rust core: config/, db/ (postgres, mysql, sqlite), state/
└── lithedb-bridge/           # Bridge binary: daemon.rs (used by Qt), cli.rs + commands/ (one-shot CLI)
src/                          # Legacy GTK4 frontend, with its own copy of config/db/state
tests/                        # Integration tests for the legacy root crate
packaging/                    # Legacy Flatpak and Arch assets (the Qt app still uses the SVG icon)
scripts/                      # build-run-qt.sh for Qt; the other scripts are legacy GTK packaging
.github/workflows/            # ci.yml and release.yml
```

## Architecture Overview

- **Flow:** Qt widgets → `BridgeClient` → `lithedb-bridge --daemon` → `lithedb-core` → database.
- **IPC:** One JSON object per line over stdin/stdout. Responses are matched to requests by `id`. Never print anything else to stdout in the bridge; use stderr for diagnostics.
- **Drivers:** Each engine implements the `DatabaseDriver` trait and is created through `DriverRegistry`. Database I/O is async, using `sqlx` on `tokio`.
- **Pools:** `pool.rs` keeps one driver per connection and database for schema and table commands, and drops idle ones after 300 seconds by default. Never hold its lock during database I/O.
- **SQL tabs:** `sessions.rs` gives each tab a dedicated `QuerySession` that lives until the tab closes. `cancel-query` stops the statement on the server.
- **Tables:** `TableRef` keeps the schema and the name apart at every layer. Quote each part on its own with `quote_table`, never a joined `schema.table`.
- **Schema tree:** `list-databases`, `list-schemas`, and `list-objects` load one branch at a time. Catalog queries are in `catalog.rs` of each driver.
- **DDL:** Qt describes a change as JSON, `build-ddl` turns it into SQL (`ddl.rs`), the user reviews it, and `run-ddl` runs exactly those statements on a connection of its own. PostgreSQL and SQLite run them in one transaction.
- **Rows:** `rows.rs` builds every `SELECT`, `INSERT`, `UPDATE`, and `DELETE` for table data. `save-rows` is one transaction, and each update or delete must match exactly one row. Write values through `literal.rs`, never by hand.
- **Jobs:** `count-rows`, `save-rows`, `export-table`, `import-csv`, and `run-ddl` run on a connection of their own and stop with `cancel-query`. They may send `{"id", "progress"}` lines before the response.
- **Import and export:** `transfer/` streams rows between the database and the file inside the bridge. Do not send whole tables over IPC.
- **Tunnels:** `ssh.rs` runs the system `ssh` below a guard process, so it ends with the bridge. The bridge binary is also the guard and the askpass program, and `main.rs` checks for that first. `pool.rs` keeps one tunnel per connection until the user disconnects.
- **Read-only:** The server session refuses writes, `check_read_only` stops SQL that would lift that, and `refuse_read_only` guards the commands that change data. A new command that writes needs that guard.
- **Values:** PostgreSQL and MySQL results use the text protocol, so the server formats every type. Do not decode result values by type.
- **SQL text:** `sql_text.rs` splits and formats SQL per engine. The editor asks the bridge (`split-sql`, `format-sql`) instead of parsing statements in C++.
- **Statements run once:** Never retry user SQL automatically, and never ignore a failed database switch.
- **Tabs:** `tabs_` holds SQL tabs and table tabs side by side. The results of a query live in the `QueryResultsPane` of its own tab.
- **Sidebar:** The tree model holds every connection, but the view is rooted at one schema (`setRootIndex`). Commands still work on the current item of the tree.
- **Results:** Query and table data are shown through `ResultTableModel`, not per-cell items.

**Rules:**
- New features go in the Qt path. Touch `src/` only for necessary compatibility fixes.
- Shared logic belongs in `lithedb-core` and is exposed through `lithedb-bridge`. Do not reimplement it in C++.
- Views go in `components/`, orchestration in `mainwindow/`, standalone dialogs in `dialogs/`. Do not add logic to `mainwindow.cpp`.
- Never block the Qt UI thread on database work; use `BridgeClient` callbacks.
- Do not break the parity IDs in `lithedb-docs/docs/PARITY_MATRIX.md` without updating that file.

## Build, Test, and Development Commands

Prerequisites per OS are in `lithedb-docs/docs/BUILD.md`.

Always pass `-p` to Cargo. Without it, `cargo build`, `cargo run`, and `cargo test` at the repo root target the legacy GTK crate and need the GTK4 libraries.

**Build and run locally:**
```bash
./scripts/build-run-qt.sh     # Build the bridge and Qt app, then launch
```

**Build step by step:**
```bash
cargo build -p lithedb-bridge --locked
cmake -S apps/lithedb-qt -B apps/lithedb-qt/build -G Ninja
cmake --build apps/lithedb-qt/build
LITHEDB_BRIDGE_BIN=$PWD/target/debug/lithedb-bridge ./apps/lithedb-qt/build/LitheDB
```

**Format, lint, and test:**
```bash
cargo fmt --all -- --check
cargo clippy -p lithedb-core -p lithedb-bridge --all-targets -- -D warnings
cargo test -p lithedb-core -p lithedb-bridge --locked
```

CI runs the format check, the bridge check, these tests, and Qt builds on Linux, Windows, and macOS. It does not run Clippy, so run it locally.

**Packaging:** Build the bridge with `--release` first, because CPack bundles `target/release/lithedb-bridge`. See `lithedb-docs/docs/QT_BUILD_AND_PACKAGING.md`.

**Environment variables:**

| Variable | Purpose |
| --- | --- |
| `LITHEDB_BRIDGE_BIN` | Path to the bridge binary |
| `LITHEDB_POOL_IDLE_SECS` | Idle session timeout; `0` disables eviction |
| `LITHEDB_SSH_BIN` | Program to run instead of `ssh` |
| `LITHEDB_MAX_QUERY_ROWS` | Query row limit; overrides `settings.json` (default 1000) |

## Coding Style & Naming Conventions

**General:**
- 4-space indentation
- No inline comments unless explaining non-obvious logic
- No copyright headers unless explicitly requested

**Rust:**
- `snake_case` for functions, variables, modules, and files; `PascalCase` for types and traits; `SCREAMING_SNAKE_CASE` for constants
- Group imports by `std`, external crates, then local modules
- Return `Result` and use `?`; avoid `unwrap` in production code paths

**C++/Qt:**
- `PascalCase` for classes, `snake_case` for files and methods, trailing underscore for members (`process_`)
- Give widgets a Qt parent so ownership is clear
- Add each new source file to `CMakeLists.txt`
- Take colors from the theme tokens (`token_color` in C++) instead of hardcoding them, and check both light and dark themes
- Use `lith_ui::icon` and the button helpers of `ui_helpers.h`; do not use icons of the system
- Wrap every text for the user in `tr()`
- Report problems with `show_notice`; use `QMessageBox` only when the user has to decide something
- Set accessible names on interactive widgets

## Testing Guidelines

- **Unit tests:** Keep them beside the code in `lithedb-core` and `lithedb-bridge`, using `#[test]` or `#[tokio::test]`.
- **Integration tests:** Put new ones in `crates/lithedb-core/tests/`. The root `tests/` directory covers only the legacy crate.
- **Live databases:** Mark these tests `#[ignore]` and read connection details from environment variables.
- **Naming:** Use descriptive `snake_case` names ending in `_test`.
- **UI:** There are no automated Qt tests. Run the app and follow the smoke test in `lithedb-docs/docs/VERIFY_CHECKLIST.md`.

Live PostgreSQL tests (`query_session_mysql` and `schema_ddl_mysql` use the same variables with the `TEST_MYSQL_` prefix):
```bash
TEST_PG_HOST=localhost TEST_PG_PORT=5432 TEST_PG_USER=user TEST_PG_PASS=pass TEST_PG_DB=db \
  cargo test -p lithedb-core --test db_postgres_value --test query_session_postgres \
  --test schema_ddl_postgres --test table_data -- --ignored
```

`table_data` covers both servers, so it needs both sets of variables. `connection_options` and the `ssh_tunnel` test of the bridge also need certificates and an SSH server: `lithedb-docs/tools/test-servers/up.sh <dir>` starts everything and writes `<dir>/env.sh`.

## Commit & Pull Request Guidelines

**Commit message format:** `<type>: <brief description>`

- `init:` — Initial implementation or new feature
- `update:` — Modifications to existing code
- `fix:` — Bug fixes
- `docs:` — Documentation changes
- `refactor:` — Code restructuring without behavior change

**Pull request requirements:**
- Describe the changes and motivation, and reference related issues
- Pass the format, lint, and test commands above, and build the Qt app
- Include screenshots or describe the visual impact for UI changes
- Update `README.md` and the related docs when user-facing behavior or the release flow changes

**Releases:** Pushing a `v*` tag builds and publishes a GitHub Release. Before tagging, keep the version in sync across the three `Cargo.toml` files, `Cargo.lock`, `apps/lithedb-qt/CMakeLists.txt`, both `PKGBUILD` files, `README.md`, and `CHANGELOG.md`.

## Security & Configuration Tips

- **Credentials:** Never commit, log, or store passwords in plaintext.
- **Password storage:** The system keyring is primary, with an AES-256-GCM encrypted fallback. See `lithedb-docs/docs/SECURITY_NOTES.md`.
- **SQL on disk:** `query_history.jsonl` and `workspace.json` contain user SQL. Write them only through `private_file.rs`, which keeps them readable by the owner only.
- **Config location:** `connections.json` and `settings.json` are in the platform config directory (`~/.config/lithedb/` on Linux).
- **Dependencies:** Prefer crates already in the workspace, and commit `Cargo.lock` changes.

## Agent-Specific Instructions

- Read the relevant module and match its patterns before editing.
- Keep changes within the task's scope; avoid unrelated refactoring.
- When adding a bridge command for Qt, add it to `daemon.rs`; the CLI in `cli.rs` and `commands/` is dispatched separately.
- Report any check you could not run, such as live-database tests or UI verification.
