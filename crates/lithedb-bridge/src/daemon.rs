use std::collections::HashMap;
use std::io::{self, BufRead, Write};
use std::path::Path;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use lithedb_core::config::connection::{ConnectionStore, DriverType};
use lithedb_core::config::history::{HistoryEntry, QueryHistory};
use lithedb_core::config::workspace;
use lithedb_core::db::catalog::{DbObject, ObjectGroup, TableRef};
use lithedb_core::db::ddl::SchemaChange;
use lithedb_core::db::driver::DatabaseDriver;
use lithedb_core::db::rows::{save_rows, RowChange, SaveError, Select, TableQuery};
use lithedb_core::db::session::{
    cancel_requested, controls_transaction, run_cancellable, run_changes, QueryError,
    TransactionState, READ_ONLY,
};
use lithedb_core::db::sql_text::{self, SqlStatement};
use lithedb_core::db::transfer::{
    export_table, import_csv, preview_csv, ExportOptions, ImportOptions, Progress,
};
use lithedb_core::ssh::{HostKey, TunnelError};
use lithedb_core::state::runtime::runtime;
use serde::de::DeserializeOwned;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use tokio::sync::watch;

use crate::payloads::{
    CompletionTable, ConnectionInput, ConnectionSummary, QueryResultPayload, StructurePayload,
};
use crate::pool::{ConnectionPool, CANCELLED};
use crate::sessions::{PendingQuery, SessionRegistry};
use crate::support::{connection_config_from_input, test_input};

#[derive(Deserialize)]
pub struct DaemonRequest {
    pub id: String,
    pub command: String,
    #[serde(default)]
    pub args: Vec<Value>,
}

#[derive(Serialize)]
struct DaemonResponse {
    id: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    ok: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    data: Option<Value>,
    #[serde(skip_serializing_if = "Option::is_none")]
    error: Option<String>,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    cancelled: bool,
    /// State of the tab's transaction after an `execute-query`.
    #[serde(skip_serializing_if = "Option::is_none")]
    transaction: Option<TransactionState>,
    /// Position of the change that made `save-rows` fail.
    #[serde(skip_serializing_if = "Option::is_none")]
    failed_change: Option<usize>,
    /// The key of an SSH server the user has to accept first.
    #[serde(skip_serializing_if = "Option::is_none")]
    host_key: Option<HostKey>,
}

impl DaemonResponse {
    fn from_result(id: String, result: Result<Value, CommandError>) -> Self {
        match result {
            Ok(data) => Self::success(id, data),
            Err(error) => Self {
                cancelled: error.cancelled,
                failed_change: error.failed_change,
                host_key: error.host_key,
                ..Self::error(id, error.message)
            },
        }
    }
    fn success(id: String, data: Value) -> Self {
        Self {
            id,
            ok: Some(true),
            data: Some(data),
            error: None,
            cancelled: false,
            transaction: None,
            failed_change: None,
            host_key: None,
        }
    }
    fn error(id: String, error: String) -> Self {
        Self {
            id,
            ok: None,
            data: None,
            error: Some(error),
            cancelled: false,
            transaction: None,
            failed_change: None,
            host_key: None,
        }
    }
}

#[derive(Default)]
struct ConnectCancels {
    pending: Mutex<HashMap<String, watch::Sender<bool>>>,
}

impl ConnectCancels {
    fn lock(&self) -> MutexGuard<'_, HashMap<String, watch::Sender<bool>>> {
        self.pending.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn begin(&self, connection_id: &str) -> watch::Receiver<bool> {
        let (sender, signal) = watch::channel(false);
        self.lock().insert(connection_id.to_string(), sender);
        signal
    }

    fn cancel(&self, connection_id: &str) {
        if let Some(sender) = self.lock().get(connection_id) {
            let _ = sender.send(true);
        }
    }

    fn end(&self, connection_id: &str) {
        self.lock().remove(connection_id);
    }
}

#[derive(Default)]
struct Daemon {
    pool: ConnectionPool,
    sessions: SessionRegistry,
    connects: ConnectCancels,
}

struct CommandError {
    message: String,
    cancelled: bool,
    failed_change: Option<usize>,
    host_key: Option<HostKey>,
}

impl From<TunnelError> for CommandError {
    fn from(error: TunnelError) -> Self {
        Self {
            host_key: error.host_key,
            ..Self::from(error.message)
        }
    }
}

impl From<String> for CommandError {
    fn from(message: String) -> Self {
        Self {
            message,
            cancelled: false,
            failed_change: None,
            host_key: None,
        }
    }
}

impl From<QueryError> for CommandError {
    fn from(error: QueryError) -> Self {
        Self {
            cancelled: matches!(error, QueryError::Cancelled(_)),
            message: error.into_message(),
            failed_change: None,
            host_key: None,
        }
    }
}

impl From<SaveError> for CommandError {
    fn from(failure: SaveError) -> Self {
        Self {
            failed_change: failure.change,
            ..Self::from(failure.error)
        }
    }
}

fn write_response(stdout: &Mutex<io::Stdout>, response: &DaemonResponse) {
    if let Ok(json) = serde_json::to_string(response) {
        write_line(stdout, &json);
    }
}

fn write_line(stdout: &Mutex<io::Stdout>, line: &str) {
    if let Ok(mut out) = stdout.lock() {
        let _ = writeln!(out, "{line}");
        let _ = out.flush();
    }
}

fn arg_str(args: &[Value], index: usize) -> Result<&str, String> {
    args.get(index)
        .and_then(|v| v.as_str())
        .ok_or_else(|| format!("missing string arg at position {index}"))
}

fn arg_as<T: DeserializeOwned>(args: &[Value], index: usize) -> Result<T, String> {
    let value = args.get(index).cloned().unwrap_or(Value::Null);
    serde_json::from_value(value).map_err(|e| format!("invalid arg at position {index}: {e}"))
}

fn arg_query(args: &[Value], index: usize) -> Result<TableQuery, String> {
    match args.get(index) {
        None | Some(Value::Null) => Ok(TableQuery::default()),
        Some(_) => arg_as(args, index),
    }
}

fn arg_u64(args: &[Value], index: usize, default: u64) -> Result<u64, String> {
    match args.get(index) {
        Some(v) if v.is_null() => Ok(default),
        Some(v) => v
            .as_u64()
            .or_else(|| v.as_str().and_then(|s| s.parse().ok()))
            .ok_or_else(|| format!("invalid u64 at position {index}")),
        None => Ok(default),
    }
}

fn to_value<T: Serialize>(value: &T) -> Result<Value, String> {
    serde_json::to_value(value).map_err(|e| e.to_string())
}

fn query_result_payload(result: lithedb_core::db::driver::QueryResult) -> Value {
    let payload = QueryResultPayload {
        columns: result.columns,
        rows: result.rows,
        rows_affected: result.rows_affected,
        execution_time_ms: result.execution_time_ms,
        truncated: result.truncated,
    };
    serde_json::to_value(&payload).unwrap_or(Value::Null)
}

fn handle_list_connections() -> Result<Value, String> {
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let connections = store.load().map_err(|e| e.to_string())?;
    let summaries: Vec<ConnectionSummary> = connections.into_iter().map(Into::into).collect();
    to_value(&summaries)
}

/// Args: [settings, cancel_id, trusted_fingerprint]. `cancel-connect` stops it by its id.
fn handle_test_connection(daemon: &Daemon, args: &[Value]) -> Result<Value, CommandError> {
    let input: ConnectionInput =
        serde_json::from_str(arg_str(args, 0)?).map_err(|e| e.to_string())?;
    let cancel_id = args.get(1).and_then(Value::as_str).unwrap_or_default();
    let trusted = args.get(2).and_then(Value::as_str).map(str::to_string);
    let mut signal = daemon.connects.begin(cancel_id);
    let test = thread::spawn(move || test_input(&input, trusted.as_deref()));
    let cancelled = runtime().block_on(async {
        while !test.is_finished() {
            tokio::select! {
                _ = cancel_requested(&mut signal) => return true,
                _ = tokio::time::sleep(Duration::from_millis(20)) => {}
            }
        }
        false
    });
    daemon.connects.end(cancel_id);
    if cancelled {
        return Err(CANCELLED.to_string().into());
    }
    match test.join() {
        Ok(result) => Ok(result.map(|()| Value::Bool(true))?),
        Err(_) => Err("The connection test failed".to_string().into()),
    }
}

fn handle_save_connection(daemon: &Daemon, payload_str: &str) -> Result<Value, String> {
    let input: ConnectionInput = serde_json::from_str(payload_str).map_err(|e| e.to_string())?;
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let mut connections = store.load().map_err(|e| e.to_string())?;
    let config = connection_config_from_input(&input);
    let mut reconnect =
        input.password.as_deref().is_some_and(|p| !p.is_empty()) || !input.ssh_secret.is_empty();
    if let Some(index) = connections
        .iter()
        .position(|existing| existing.id == config.id)
    {
        reconnect |= !config.connects_like(&connections[index]);
        connections[index] = config.clone();
    } else {
        connections.push(config.clone());
    }
    // Without a keyring this fails, and then nothing is saved that would be saved twice later.
    if input.save_password.unwrap_or(false) {
        store
            .save_password(&config.id, input.password.as_deref().unwrap_or_default())
            .map_err(|e| e.to_string())?;
    }
    if !input.ssh_secret.is_empty() {
        store
            .save_ssh_secret(&config.id, &input.ssh_secret)
            .map_err(|e| e.to_string())?;
    }
    store.save(&connections).map_err(|e| e.to_string())?;
    if reconnect {
        daemon.sessions.close_connection(&config.id);
        daemon.pool.disconnect(&config.id);
    }
    // The window keeps its tabs when only the name, color or folder changed.
    let mut summary = to_value(&ConnectionSummary::from(config))?;
    summary["reconnect"] = Value::Bool(reconnect);
    Ok(summary)
}

fn handle_delete_connection(daemon: &Daemon, connection_id: &str) -> Result<Value, String> {
    daemon.sessions.close_connection(connection_id);
    daemon.pool.disconnect(connection_id);
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let mut connections = store.load().map_err(|e| e.to_string())?;
    let original_len = connections.len();
    connections.retain(|c| c.id != connection_id);
    if connections.len() == original_len {
        return Err("connection not found".to_string());
    }
    store.save(&connections).map_err(|e| e.to_string())?;
    store
        .delete_password(connection_id)
        .map_err(|e| e.to_string())?;
    Ok(Value::Bool(true))
}

/// Args: [connection_id, trusted_fingerprint]
fn handle_connect(daemon: &Daemon, args: &[Value]) -> Result<Value, CommandError> {
    let connection_id = arg_str(args, 0)?;
    let trusted = args.get(1).and_then(Value::as_str);
    let signal = daemon.connects.begin(connection_id);
    let result = daemon
        .pool
        .connect(connection_id, "", Some(signal), trusted);
    daemon.connects.end(connection_id);
    Ok(result.map(|_| Value::Bool(true))?)
}

fn handle_disconnect(daemon: &Daemon, connection_id: &str) -> Value {
    daemon.connects.cancel(connection_id);
    daemon.sessions.close_connection(connection_id);
    daemon.pool.disconnect(connection_id);
    Value::Bool(true)
}

fn handle_list_databases(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let state = pool.acquire(arg_str(args, 0)?, "", None)?;
    to_value(&runtime().block_on(state.list_visible_databases())?)
}

/// Args: [connection_id, database]
fn handle_list_schemas(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let state = pool.acquire(arg_str(args, 0)?, arg_str(args, 1)?, None)?;
    to_value(&runtime().block_on(state.list_schemas())?)
}

/// Args: [connection_id, database, schema, group]
fn handle_list_objects(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let database = arg_str(args, 1)?;
    let group: ObjectGroup = arg_as(args, 3)?;
    let state = pool.acquire(arg_str(args, 0)?, database, None)?;
    to_value(&runtime().block_on(state.list_objects(database, arg_str(args, 2)?, group))?)
}

/// Args: [connection_id, database, object]
fn handle_object_ddl(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let object: DbObject = arg_as(args, 2)?;
    let state = pool.acquire(arg_str(args, 0)?, arg_str(args, 1)?, None)?;
    to_value(&runtime().block_on(state.object_ddl(object))?)
}

/// Args: [connection_id, database, change]. Returns the statements without running them.
fn handle_build_ddl(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let change: SchemaChange = arg_as(args, 2)?;
    let state = pool.acquire(arg_str(args, 0)?, arg_str(args, 1)?, None)?;
    to_value(&runtime().block_on(state.plan_change(change))?)
}

/// Args: [connection_id, database, table, page, page_size, query]
fn handle_fetch_table(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let table: TableRef = arg_as(args, 2)?;
    let page = arg_u64(args, 3, 0)?;
    let page_size = arg_u64(args, 4, 100)?;
    let query = arg_query(args, 5)?;
    let state = pool.acquire(arg_str(args, 0)?, arg_str(args, 1)?, None)?;
    let driver = state.driver()?;
    let offset = page.saturating_mul(page_size);
    let result = runtime().block_on(driver.fetch_table_data(&table, &query, offset, page_size))?;
    Ok(query_result_payload(result))
}

/// Args: [path, delimiter]. Without a delimiter it is detected.
fn handle_preview_csv(args: &[Value]) -> Result<Value, String> {
    let delimiter = args.get(1).and_then(Value::as_str);
    to_value(&preview_csv(Path::new(arg_str(args, 0)?), delimiter)?)
}

fn handle_table_structure(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table: TableRef = arg_as(args, 2)?;
    let state = pool.acquire(cid, database, None)?;
    let columns = runtime().block_on(async { state.list_columns(database, &table).await })?;
    let fks = runtime().block_on(async { state.list_foreign_keys(database, &table).await })?;
    let idxs = runtime().block_on(async { state.list_indexes(database, &table).await })?;
    to_value(&StructurePayload::new(columns, fks, idxs))
}

/// The server refuses writes as well. Checking first gives the same clear message everywhere.
fn refuse_read_only(connection_id: &str) -> Result<(), String> {
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let connections = store.load().map_err(|e| e.to_string())?;
    let read_only = connections
        .iter()
        .any(|c| c.id == connection_id && c.options.read_only);
    if read_only {
        return Err(READ_ONLY.to_string());
    }
    Ok(())
}

fn handle_create_database(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let db_name = arg_str(args, 1)?;
    refuse_read_only(cid)?;
    let state = pool.acquire(cid, "", None)?;
    runtime().block_on(async { state.create_database(db_name).await })?;
    Ok(Value::Bool(true))
}

fn handle_drop_database(daemon: &Daemon, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let db_name = arg_str(args, 1)?;
    refuse_read_only(cid)?;
    let state = daemon.pool.acquire(cid, "", None)?;
    daemon.sessions.close_idle_on_database(cid, db_name);
    daemon.pool.disconnect_database(cid, db_name);
    runtime().block_on(async { state.drop_database(db_name).await })?;
    Ok(Value::Bool(true))
}

fn arg_driver(args: &[Value], index: usize) -> Result<DriverType, String> {
    let driver = args.get(index).cloned().unwrap_or(Value::Null);
    serde_json::from_value(driver).map_err(|e| e.to_string())
}

/// Args: [driver, sql, cursor]. With a cursor, only the statement around it is returned.
fn handle_split_sql(args: &[Value]) -> Result<Value, String> {
    let driver = arg_driver(args, 0)?;
    let sql = arg_str(args, 1)?;
    let statements = match args.get(2).and_then(Value::as_u64) {
        Some(cursor) => sql_text::statement_at(&driver, sql, cursor as usize)
            .into_iter()
            .collect(),
        None => sql_text::split(&driver, sql),
    };
    let statements: Vec<Value> = statements
        .into_iter()
        .map(|SqlStatement { text, start, end }| {
            serde_json::json!({ "text": text, "start": start, "end": end })
        })
        .collect();
    Ok(Value::Array(statements))
}

fn handle_list_completions(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let database = arg_str(args, 1)?;
    let state = pool.acquire(arg_str(args, 0)?, database, None)?;
    let columns = runtime().block_on(async { state.list_all_columns(database).await })?;
    let mut tables: Vec<CompletionTable> = Vec::new();
    for column in columns {
        match tables.last_mut() {
            Some(table) if table.name == column.table && table.schema == column.schema => {
                table.columns.push(column.column);
            }
            _ => tables.push(CompletionTable {
                schema: column.schema,
                name: column.table,
                visible: column.visible,
                columns: vec![column.column],
            }),
        }
    }
    to_value(&tables)
}

/// Commands that report more than a message when they fail.
fn dispatch(daemon: &Daemon, req: &DaemonRequest) -> Result<Value, CommandError> {
    match req.command.as_str() {
        "test-connection" => handle_test_connection(daemon, &req.args),
        "connect-connection" => handle_connect(daemon, &req.args),
        _ => Ok(run_command(daemon, req)?),
    }
}

fn run_command(daemon: &Daemon, req: &DaemonRequest) -> Result<Value, String> {
    let pool = &daemon.pool;
    pool.evict_idle();

    let a = &req.args;
    match req.command.as_str() {
        "list-connections" => handle_list_connections(),
        "save-connection" => handle_save_connection(daemon, arg_str(a, 0)?),
        "delete-connection" => handle_delete_connection(daemon, arg_str(a, 0)?),
        "list-ssh-hosts" => to_value(&lithedb_core::ssh::configured_hosts()),
        "cancel-connect" | "disconnect-connection" => Ok(handle_disconnect(daemon, arg_str(a, 0)?)),
        "cancel-query" => Ok(Value::Bool(daemon.sessions.cancel(arg_str(a, 0)?))),
        "close-session" => {
            daemon.sessions.close(arg_str(a, 0)?);
            Ok(Value::Bool(true))
        }
        "split-sql" => handle_split_sql(a),
        "format-sql" => {
            let driver = arg_driver(a, 0)?;
            Ok(Value::String(sql_text::format(&driver, arg_str(a, 1)?)))
        }
        "list-completions" => handle_list_completions(pool, a),
        "list-history" => {
            let limit = arg_u64(a, 1, 500)? as usize;
            let history = QueryHistory::new().map_err(|e| e.to_string())?;
            let entries = history.list(arg_str(a, 0)?, limit);
            to_value(&entries.map_err(|e| e.to_string())?)
        }
        "clear-history" => {
            let history = QueryHistory::new().map_err(|e| e.to_string())?;
            history.clear().map_err(|e| e.to_string())?;
            Ok(Value::Bool(true))
        }
        "load-workspace" => Ok(workspace::load()),
        "save-workspace" => {
            let value = a.first().ok_or("missing workspace")?;
            workspace::save(value).map_err(|e| e.to_string())?;
            Ok(Value::Bool(true))
        }
        "list-databases" => handle_list_databases(pool, a),
        "list-schemas" => handle_list_schemas(pool, a),
        "list-objects" => handle_list_objects(pool, a),
        "object-ddl" => handle_object_ddl(pool, a),
        "build-ddl" => handle_build_ddl(pool, a),
        "fetch-table" => handle_fetch_table(pool, a),
        "table-structure" => handle_table_structure(pool, a),
        "preview-csv" => handle_preview_csv(a),
        "create-database" => handle_create_database(pool, a),
        "drop-database" => handle_drop_database(daemon, a),
        other => Err(format!("unknown command: {other}")),
    }
}

/// Commands that must stay in request order and responsive while workers are blocked.
fn runs_on_reader_thread(command: &str) -> bool {
    matches!(
        command,
        "cancel-connect"
            | "disconnect-connection"
            | "cancel-query"
            | "close-session"
            | "save-workspace"
    )
}

enum Work {
    Statement { autocommit: bool },
    Changes(Vec<String>),
    CountRows(TableRef, TableQuery),
    SaveRows(TableRef, Vec<RowChange>),
    Export(TableRef, TableQuery, ExportOptions),
    Import(TableRef, ImportOptions),
}

/// Commands that run on a session, so `cancel-query` can stop them.
fn runs_on_session(command: &str) -> bool {
    matches!(
        command,
        "execute-query" | "run-ddl" | "count-rows" | "save-rows" | "export-table" | "import-csv"
    )
}

struct QueryRequest {
    query: PendingQuery,
    connection_id: String,
    database: String,
    sql: String,
    session_id: String,
    work: Work,
}

/// Every command starts with [connection_id, database] and has the session id at position 3:
/// - `execute-query`: [.., sql, session_id, autocommit]
/// - `run-ddl`: [.., statements, session_id]
/// - `count-rows`: [.., table, session_id, query]
/// - `save-rows`: [.., table, session_id, changes]
/// - `export-table`: [.., table, session_id, query, options]
/// - `import-csv`: [.., table, session_id, options]
fn begin_query(daemon: &Daemon, command: &str, args: &[Value]) -> Result<QueryRequest, String> {
    let connection_id = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let mut sql = String::new();
    let work = match command {
        "run-ddl" => {
            let statements: Vec<String> = arg_as(args, 2)?;
            sql = statements.join(";\n");
            Work::Changes(statements)
        }
        "count-rows" => Work::CountRows(arg_as(args, 2)?, arg_query(args, 4)?),
        "save-rows" => Work::SaveRows(arg_as(args, 2)?, arg_as(args, 4)?),
        "export-table" => Work::Export(arg_as(args, 2)?, arg_query(args, 4)?, arg_as(args, 5)?),
        "import-csv" => Work::Import(arg_as(args, 2)?, arg_as(args, 4)?),
        _ => {
            sql = arg_str(args, 2)?.to_string();
            let autocommit = args.get(4).and_then(Value::as_bool).unwrap_or(true);
            Work::Statement { autocommit }
        }
    };
    if !matches!(
        work,
        Work::Statement { .. } | Work::CountRows(..) | Work::Export(..)
    ) {
        refuse_read_only(connection_id)?;
    }
    let session_id = arg_str(args, 3)?;
    let query = daemon.sessions.begin(session_id, connection_id, database)?;
    Ok(QueryRequest {
        query,
        connection_id: connection_id.to_string(),
        database: database.to_string(),
        sql,
        session_id: session_id.to_string(),
        work,
    })
}

fn table_job(
    daemon: &Daemon,
    query: PendingQuery,
    driver: &dyn DatabaseDriver,
    work: Work,
    progress: Progress<'_>,
) -> Result<Value, CommandError> {
    let dialect = driver.driver_type();
    let changes_schema = matches!(work, Work::Changes(_));
    let rows = query.run_job(&daemon.pool, |session, signal| {
        runtime().block_on(async {
            match work {
                Work::Statement { .. } => Err("not a table command".to_string().into()),
                // PostgreSQL and SQLite can undo schema changes. MySQL commits each one.
                Work::Changes(statements) => {
                    let transactional = dialect != DriverType::MySQL;
                    run_changes(session, &statements, transactional, signal).await?;
                    Ok(0)
                }
                Work::CountRows(table, query) => {
                    let sql = driver.table_sql(&table, &query, Select::Count).await?;
                    let result = run_cancellable(session, &sql, 1, signal).await?;
                    let count = result.rows.first().and_then(|row| row.first()?.as_ref());
                    count
                        .and_then(|count| count.parse().ok())
                        .ok_or_else(|| "The server returned no count".to_string().into())
                }
                Work::SaveRows(table, changes) => {
                    Ok(save_rows(session, &dialect, &table, &changes, signal).await?)
                }
                Work::Export(table, query, options) => Ok(export_table(
                    driver, session, &table, &query, &options, progress, signal,
                )
                .await?),
                Work::Import(table, options) => {
                    Ok(import_csv(session, &dialect, &table, &options, progress, signal).await?)
                }
            }
        })
    });
    rows.map(|rows: u64| {
        if changes_schema {
            Value::Bool(true)
        } else {
            Value::from(rows)
        }
    })
}

fn run_table_job(
    daemon: &Daemon,
    stdout: &Mutex<io::Stdout>,
    id: &str,
    request: QueryRequest,
) -> Result<Value, CommandError> {
    let progress = |rows: u64| {
        let line = serde_json::json!({ "id": id, "progress": rows });
        write_line(stdout, &line.to_string());
    };
    let result = daemon
        .pool
        .acquire(&request.connection_id, &request.database, None)
        .and_then(|state| state.driver())
        .map_err(CommandError::from)
        .and_then(|driver| {
            table_job(
                daemon,
                request.query,
                driver.as_ref(),
                request.work,
                &progress,
            )
        });
    daemon.sessions.close(&request.session_id);
    result
}

fn run_query(daemon: &Daemon, stdout: &Mutex<io::Stdout>, id: String, request: QueryRequest) {
    let started = SystemTime::now();
    let clock = Instant::now();
    let mut entry = HistoryEntry {
        time: started
            .duration_since(UNIX_EPOCH)
            .map_or(0, |d| d.as_millis() as i64),
        connection_id: request.connection_id.clone(),
        database: request.database.clone(),
        sql: request.sql.clone(),
        duration_ms: 0,
        status: String::new(),
        rows: 0,
    };
    let (result, transaction) = if let Work::Statement { autocommit } = request.work {
        let (result, transaction) = request.query.run(&daemon.pool, &request.sql, autocommit);
        entry.rows = result.as_ref().map_or(0, |r| r.rows_affected);
        let result = result.map(query_result_payload).map_err(CommandError::from);
        (result, Some(transaction))
    } else {
        (run_table_job(daemon, stdout, &id, request), None)
    };
    entry.duration_ms = clock.elapsed().as_millis() as u64;
    entry.status = match &result {
        Ok(_) => "ok",
        Err(error) if error.cancelled => "stopped",
        Err(_) => "failed",
    }
    .to_string();
    let response = DaemonResponse {
        transaction,
        ..DaemonResponse::from_result(id, result)
    };
    write_response(stdout, &response);
    if entry.sql.is_empty() || controls_transaction(&entry.sql) {
        return;
    }
    if let Err(error) = QueryHistory::new().and_then(|history| history.append(&entry)) {
        eprintln!("could not save the query history: {error}");
    }
}

pub fn run_daemon() -> Result<(), String> {
    let stdin = io::stdin();
    let stdout = Arc::new(Mutex::new(io::stdout()));
    let daemon = Arc::new(Daemon::default());
    let active_workers = Arc::new(AtomicUsize::new(0));

    for line in stdin.lock().lines() {
        let line = match line {
            Ok(l) => l,
            Err(_) => break,
        };
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }

        let request: DaemonRequest = match serde_json::from_str(trimmed) {
            Ok(r) => r,
            Err(err) => {
                let resp = DaemonResponse::error(String::new(), format!("invalid request: {err}"));
                write_response(&stdout, &resp);
                continue;
            }
        };

        if request.command == "exit" {
            let response = DaemonResponse::success(request.id, Value::Bool(true));
            write_response(&stdout, &response);
            break;
        }

        if runs_on_reader_thread(&request.command) {
            let result = run_command(&daemon, &request).map_err(CommandError::from);
            write_response(&stdout, &DaemonResponse::from_result(request.id, result));
            continue;
        }

        let query = if runs_on_session(&request.command) {
            match begin_query(&daemon, &request.command, &request.args) {
                Ok(query) => Some(query),
                Err(error) => {
                    write_response(&stdout, &DaemonResponse::error(request.id, error));
                    continue;
                }
            }
        } else {
            None
        };

        let daemon_w = Arc::clone(&daemon);
        let stdout_w = Arc::clone(&stdout);
        let active_w = Arc::clone(&active_workers);
        active_workers.fetch_add(1, Ordering::SeqCst);
        thread::spawn(move || {
            if let Some(query) = query {
                run_query(&daemon_w, &stdout_w, request.id, query);
            } else {
                let result = dispatch(&daemon_w, &request);
                write_response(&stdout_w, &DaemonResponse::from_result(request.id, result));
            }
            active_w.fetch_sub(1, Ordering::SeqCst);
        });
    }

    daemon.sessions.close_all();
    // Wait briefly for in-flight workers so their connections close cleanly.
    for _ in 0..50 {
        if active_workers.load(Ordering::SeqCst) == 0 {
            break;
        }
        thread::sleep(Duration::from_millis(100));
    }
    daemon.pool.disconnect_all();
    Ok(())
}
