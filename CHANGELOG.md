# Changelog

All notable changes to this project should be documented in this file.

The format is intentionally lightweight and release-oriented.

## [Unreleased]

## [2.0.0] - 2026-12-30

### Changed

- New look for the whole app in light and dark, with its own icons that are the same on every system
- Tables and SQL queries share one strip of tabs
- Every SQL tab shows its own results below the editor; each run replaces the results of the previous one
- The sidebar shows one connection at a time, with pickers for the connection, database, and schema
- The bar with Save and Discard appears only while a table has unsaved rows
- Problems are reported above the tabs instead of in a message box, unless there is something to decide
- Column headers of a table show the type, and its numbers are aligned to the right
- `Ctrl+W` closes table tabs too, and Enter opens the selected table in the sidebar
- Drop Database acts on the database shown in the sidebar
- A new query tab starts on the connection and database shown in the sidebar

### Added

- Welcome page with the saved connections and a button for each kind of database
- Copy menu and right-click menu for query results

### Fixed

- The preferences for rows per page, the question before closing a tab, and connecting at startup had no effect
- The chosen theme was forgotten when the app closed

### Notes

- Saved connections, passwords, query history, and open SQL tabs of 1.1.0 are kept
- The smallest window size is now 900 x 540
- Updated release metadata across Cargo, Qt CMake, Arch packages, and README to `2.0.0`

## [1.1.0] - 2026-12-30

### Added

- Stop button (`Ctrl+.`) that cancels only the query running in the current tab
- Each SQL tab keeps its own database session, so temporary tables and `BEGIN`/`COMMIT` work across runs
- Run the selection, the statement at the cursor (`Ctrl+Enter`), or the whole script (`Ctrl+Shift+Enter`) with a result per statement
- Auto-commit switch with Commit and Roll Back for each SQL tab
- SQL editor with line numbers, completion for keywords, tables, and columns, find and replace, and SQL formatting
- Query history, opening and saving `.sql` files, and SQL tabs that reopen after a restart
- SSH tunnels through the OpenSSH client of the system, with its configuration, agent, keys, and known hosts; an unknown server key is shown before it is trusted
- SSL modes that verify the certificate authority and the host name, and client certificates
- Read-only connections that refuse every change
- Folders and colors for connections; tabs show the color of their connection
- Filter a table by column values or a `WHERE` condition, and count all matching rows
- Go from a foreign key value to the row it refers to
- Edit, add, and delete any number of rows, then save them in one transaction; a cell can be set to NULL or to empty text
- Export a whole table or the filtered rows to CSV, JSON, or SQL `INSERT`, with progress and a Stop button
- Import CSV files with a column mapping, in one transaction; an error names the line in the file
- Every PostgreSQL schema is available, not only `public`
- Schema tree with tables, views, functions, triggers, and sequences that loads each branch when it is opened
- View the DDL of any object in the tree
- Create, rename, truncate, and drop tables, and change columns, indexes, and foreign keys, always with the SQL shown before it runs and a Stop button while it runs
- Query results show affected rows, run time, and a notice when only the first rows are loaded

### Changed

- Enter confirms a cell in the table grid; the Save button writes all changes, including deleted rows
- Click a column header to sort, and a third time to clear the sorting. The separate sort fields are gone
- Copying a cell or row of a table is in the right-click menu
- CSV files and copied rows leave NULL empty instead of writing the word `NULL`
- The sidebar filter searches the branches that have been opened, because the tree no longer loads every table on connect
- Refresh Schema reloads the selected connection and keeps open branches open
- `Ctrl+Enter` runs only the statement at the cursor instead of the whole tab
- Upgraded `sqlx` to 0.8.6, which removes the warning about future Rust versions
- MySQL binary values that contain readable text are shown as text in query results, other binary values stay in hex
- `Ctrl+F` finds text while the SQL editor has focus, and still focuses the sidebar filter elsewhere
- PostgreSQL query results use the server's own text format, like the table view
- MongoDB is no longer announced in the README; this release stays with SQL databases
- Updated release metadata across Cargo, Qt CMake, Arch packages, and README to `1.1.0`

### Fixed

- New Database and Drop Database from the menu could run on another connected server than the one shown in the dialog
- Closing the connection form while a test was still running could crash the app; a running test can now be stopped
- Saving a connection failed without a system keyring even when it had no password, and saving again created a copy
- Editing one connection emptied the tree of the other open connections
- Sorting a number or date column in PostgreSQL and MySQL compared the values as text, such as 1, 10, 2
- Changing or deleting a row of a table without a primary key also changed rows with the same values
- Clearing a cell stored NULL, so empty text could not be saved
- Rows could be repeated or skipped between pages of a table with a primary key
- Rows of MySQL tables with a binary primary key could not be changed
- Switching tabs while a table was loading could show the structure of another table
- Table tabs stayed open after their connection was closed
- A failing SQL statement was sent to the server a second time
- MySQL `TIME` values that are negative or longer than 24 hours were wrong or stopped the query
- Query results showed NULL for many types that had a value, such as MySQL `DECIMAL`, `TIMESTAMP`, and `JSON`, and PostgreSQL arrays and enums
- PostgreSQL dates such as `infinity` in a query result could crash the bridge
- PostgreSQL `money` was shown 100 times too large
- SQL could run on the wrong database when switching databases failed
- One slow query blocked every other tab and connection
- Possible crash when closing a tab while its query or table was still loading
- AppImage and macOS DMG builds in the release workflow, which failed with newer GCC and CMake versions on the GitHub runners

## [1.0.3] - 2026-07-08

### Added

- Multiple simultaneous database connections support
- MongoDB roadmap announcement in README

### Fixed

- NSIS escape sequences for Windows installer builds
- CPACK_INCLUDE_TOPLEVEL_DIRECTORY compatibility with Windows NSIS generator

### Changed

- Updated release metadata across Cargo, Qt CMake, and README to `1.0.3`
- Enhanced README with multiple connections workflow documentation

## [1.0.2] - 2026-06-28

### Changed

- Updated release metadata across Cargo, Qt CMake, packaging files, README, and release guidance to `1.0.2`
- Prepared the repository for the `v1.0.2` production release tag

## [1.0.1] - 2026-06-16

### Changed

- Updated release metadata across Cargo, Qt CMake, packaging files, and release guidance to `1.0.1`
- Prepared the repository for the `v1.0.1` production release tag

## [1.0.0] - 2026-06-11

### Added

- Production release documentation for the Qt6 desktop frontend
- GitHub Actions CI workflow for bridge and cross-platform Qt build validation
- Multi-platform release workflow documentation aligned with Linux, Windows, and macOS packaging

### Changed

- Promoted the Qt6 frontend to the official production UI
- Froze the GTK frontend as a legacy, non-release target kept in-repo for compatibility
- Updated version metadata across Cargo, CMake, packaging files, docs, and release guidance to `1.0.0`
- Reframed `README.md` and `lithedb-docs/docs/` around the Qt production release line

## [0.1.2] - 2026-06-03

### Added

- GitHub Actions release workflow plan documentation
- GitHub Actions workflow to build and publish `.deb`, `.rpm`, and `.pkg.tar.zst` assets on pushed `v*` tags
- Release automation notes in `README.md`
- Initial `CHANGELOG.md`

### Changed

- Synced release metadata for `0.1.2` across Cargo and packaging files
- Refined `README.md` for end users, builders, and maintainers

## [0.1.0] - Initial release

### Added

- Native Linux database client with PostgreSQL, MySQL, and SQLite support
- GTK4/libadwaita desktop UI
- Secure credential storage with keyring and encrypted fallback
- SQL editor, schema browser, table data viewer, and Linux packaging support
