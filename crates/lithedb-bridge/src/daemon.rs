use std::collections::HashMap;
use std::io::{self, BufRead, Write};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use lithedb_core::config::connection::{ConnectionConfig, ConnectionStore, DriverType};
use lithedb_core::config::history::{HistoryEntry, QueryHistory};
use lithedb_core::config::workspace;
use lithedb_core::db::driver::CellValue;
use lithedb_core::db::session::{controls_transaction, QueryError, TransactionState};
use lithedb_core::db::sql_text::{self, SqlStatement};
use lithedb_core::state::app_state::AppState;
use lithedb_core::state::runtime::runtime;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use tokio::sync::watch;

use crate::payloads::{
    ColumnInfoPayload, ConnectionInput, ConnectionSummary, ForeignKeyPayload, IndexPayload,
    QueryResultPayload, SchemaDatabase, StructurePayload,
};
use crate::pool::ConnectionPool;
use crate::sessions::{PendingQuery, SessionRegistry};
use crate::support::{connection_config_from_input, resolve_password};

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
}

impl DaemonResponse {
    fn from_result(id: String, result: Result<Value, CommandError>) -> Self {
        match result {
            Ok(data) => Self::success(id, data),
            Err(error) => Self {
                cancelled: error.cancelled,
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
}

impl From<String> for CommandError {
    fn from(message: String) -> Self {
        Self {
            message,
            cancelled: false,
        }
    }
}

impl From<QueryError> for CommandError {
    fn from(error: QueryError) -> Self {
        Self {
            cancelled: matches!(error, QueryError::Cancelled(_)),
            message: error.into_message(),
        }
    }
}

fn write_response(stdout: &Mutex<io::Stdout>, response: &DaemonResponse) {
    if let Ok(json) = serde_json::to_string(response) {
        if let Ok(mut out) = stdout.lock() {
            let _ = writeln!(out, "{json}");
            let _ = out.flush();
        }
    }
}

fn arg_str(args: &[Value], index: usize) -> Result<&str, String> {
    args.get(index)
        .and_then(|v| v.as_str())
        .ok_or_else(|| format!("missing string arg at position {index}"))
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

fn parse_cell_values(json: &str) -> Result<Vec<CellValue>, String> {
    let raw: Value = serde_json::from_str(json).map_err(|err| err.to_string())?;
    let array = raw
        .as_array()
        .ok_or_else(|| "cell payload must be an array".to_string())?;
    let mut cells = Vec::with_capacity(array.len());
    for value in array {
        let object = value
            .as_object()
            .ok_or_else(|| "cell payload entries must be objects".to_string())?;
        let column = object
            .get("column")
            .and_then(|v| v.as_str())
            .ok_or_else(|| "cell payload missing column".to_string())?;
        let data_type = object
            .get("data_type")
            .and_then(|v| v.as_str())
            .ok_or_else(|| "cell payload missing data_type".to_string())?;
        let val = object.get("value").and_then(|v| {
            if v.is_null() {
                None
            } else {
                v.as_str().map(ToOwned::to_owned)
            }
        });
        cells.push(CellValue {
            column: column.to_string(),
            data_type: data_type.to_string(),
            value: val,
        });
    }
    Ok(cells)
}

fn parse_sort_order(args: &[Value]) -> Option<(String, bool)> {
    // Daemon args are 0-based JSON array: [cid, db, table, page, page_size, sort_col, sort_asc]
    let col = args
        .get(5)
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .to_string();
    if col.trim().is_empty() {
        return None;
    }
    let asc = match args.get(6) {
        Some(v) if v.is_boolean() => v.as_bool().unwrap_or(true),
        Some(v) if v.is_string() => {
            let s = v.as_str().unwrap_or("true");
            !(s.eq_ignore_ascii_case("false") || s == "0")
        }
        _ => true,
    };
    Some((col, asc))
}

fn handle_list_connections() -> Result<Value, String> {
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let connections = store.load().map_err(|e| e.to_string())?;
    let summaries: Vec<ConnectionSummary> = connections
        .into_iter()
        .map(|c| ConnectionSummary {
            id: c.id,
            name: c.name,
            driver: format!("{:?}", c.driver),
            host: c.host,
            port: c.port,
            username: c.username,
            database: c.database,
            ssl: c.ssl,
        })
        .collect();
    to_value(&summaries)
}

fn handle_test_connection(payload_str: &str) -> Result<Value, String> {
    let input: ConnectionInput = serde_json::from_str(payload_str).map_err(|e| e.to_string())?;
    let config = connection_config_from_input(&input);
    let password = resolve_password(&input)?;
    runtime().block_on(async { AppState::test_connection(config, password).await })?;
    Ok(Value::Bool(true))
}

fn handle_save_connection(daemon: &Daemon, payload_str: &str) -> Result<Value, String> {
    let input: ConnectionInput = serde_json::from_str(payload_str).map_err(|e| e.to_string())?;
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let mut connections = store.load().map_err(|e| e.to_string())?;
    let config = connection_config_from_input(&input);
    let mut reconnect = input.password.as_deref().is_some_and(|p| !p.is_empty());
    if let Some(index) = connections
        .iter()
        .position(|existing| existing.id == config.id)
    {
        let renamed = ConnectionConfig {
            name: config.name.clone(),
            ..connections[index].clone()
        };
        reconnect |= renamed != config;
        connections[index] = config.clone();
    } else {
        connections.push(config.clone());
    }
    store.save(&connections).map_err(|e| e.to_string())?;
    if input.save_password.unwrap_or(false) {
        store
            .save_password(&config.id, input.password.as_deref().unwrap_or_default())
            .map_err(|e| e.to_string())?;
    }
    if reconnect {
        daemon.sessions.close_connection(&config.id);
        daemon.pool.disconnect(&config.id);
    }
    let summary = ConnectionSummary {
        id: config.id,
        name: config.name,
        driver: match config.driver {
            DriverType::PostgreSQL => "PostgreSQL".to_string(),
            DriverType::MySQL => "MySQL".to_string(),
            DriverType::SQLite => "SQLite".to_string(),
        },
        host: config.host,
        port: config.port,
        username: config.username,
        database: config.database,
        ssl: config.ssl,
    };
    to_value(&summary)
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

fn handle_connect(daemon: &Daemon, connection_id: &str) -> Result<Value, String> {
    let signal = daemon.connects.begin(connection_id);
    let result = daemon.pool.acquire(connection_id, "", Some(signal));
    daemon.connects.end(connection_id);
    result.map(|_| Value::Bool(true))
}

fn handle_disconnect(daemon: &Daemon, connection_id: &str) -> Value {
    daemon.connects.cancel(connection_id);
    daemon.sessions.close_connection(connection_id);
    daemon.pool.disconnect(connection_id);
    Value::Bool(true)
}

fn handle_list_schema(pool: &ConnectionPool, cid: &str) -> Result<Value, String> {
    let state = pool.acquire(cid, "", None)?;
    let store = ConnectionStore::new().map_err(|e| e.to_string())?;
    let connections = store.load().map_err(|e| e.to_string())?;
    let config = connections
        .iter()
        .find(|c| c.id == cid)
        .cloned()
        .ok_or_else(|| format!("connection not found: {cid}"))?;
    let databases = runtime().block_on(async { state.list_schema().await })?;
    if matches!(config.driver, DriverType::SQLite) {
        let out: Vec<SchemaDatabase> = databases
            .into_iter()
            .map(|(database, tables)| SchemaDatabase { database, tables })
            .collect();
        return to_value(&out);
    }
    if databases.len() == 1 && !databases[0].1.is_empty() {
        let out: Vec<SchemaDatabase> = databases
            .into_iter()
            .map(|(database, tables)| SchemaDatabase { database, tables })
            .collect();
        return to_value(&out);
    }
    let mut out = Vec::new();
    for (database, _tables) in databases {
        let tables = runtime().block_on(async { state.list_tables_for(&database).await })?;
        out.push(SchemaDatabase { database, tables });
    }
    to_value(&out)
}

fn handle_fetch_table(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table = arg_str(args, 2)?;
    let page = arg_u64(args, 3, 0)?;
    let page_size = arg_u64(args, 4, 100)?;
    let order_by = parse_sort_order(args);
    let state = pool.acquire(cid, database, None)?;
    let result = runtime().block_on(async {
        state
            .load_table_data(database, table, page, page_size, order_by)
            .await
    })?;
    Ok(query_result_payload(result))
}

fn handle_table_structure(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table = arg_str(args, 2)?;
    let state = pool.acquire(cid, database, None)?;
    let columns = runtime().block_on(async { state.list_columns(database, table).await })?;
    let fks = runtime().block_on(async { state.list_foreign_keys(database, table).await })?;
    let idxs = runtime().block_on(async { state.list_indexes(database, table).await })?;
    let payload = StructurePayload {
        columns: columns
            .into_iter()
            .map(|c| ColumnInfoPayload {
                name: c.name,
                data_type: c.data_type,
                nullable: c.nullable,
                is_primary_key: c.is_primary_key,
                auto_increment: c.auto_increment,
            })
            .collect(),
        foreign_keys: fks
            .into_iter()
            .map(|fk| ForeignKeyPayload {
                name: fk.name,
                column: fk.column,
                referenced_table: fk.referenced_table,
                referenced_column: fk.referenced_column,
            })
            .collect(),
        indexes: idxs
            .into_iter()
            .map(|i| IndexPayload {
                name: i.name,
                columns: i.columns,
                unique: i.unique,
                primary: i.primary,
            })
            .collect(),
    };
    to_value(&payload)
}

fn handle_insert_row(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table = arg_str(args, 2)?;
    let values_json = arg_str(args, 3)?;
    let values = parse_cell_values(values_json)?;
    let state = pool.acquire(cid, database, None)?;
    let affected = runtime().block_on(async { state.insert_row(table, values).await })?;
    Ok(Value::Number(affected.into()))
}

fn handle_update_row(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table = arg_str(args, 2)?;
    let changes_json = arg_str(args, 3)?;
    let keys_json = arg_str(args, 4)?;
    let changes = parse_cell_values(changes_json)?;
    let keys = parse_cell_values(keys_json)?;
    let state = pool.acquire(cid, database, None)?;
    let affected = runtime().block_on(async { state.update_row(table, changes, keys).await })?;
    Ok(Value::Number(affected.into()))
}

fn handle_delete_row(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let table = arg_str(args, 2)?;
    let keys_json = arg_str(args, 3)?;
    let keys = parse_cell_values(keys_json)?;
    let state = pool.acquire(cid, database, None)?;
    let affected = runtime().block_on(async { state.delete_row(table, keys).await })?;
    Ok(Value::Number(affected.into()))
}

fn handle_create_database(pool: &ConnectionPool, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let db_name = arg_str(args, 1)?;
    let state = pool.acquire(cid, "", None)?;
    runtime().block_on(async { state.create_database(db_name).await })?;
    Ok(Value::Bool(true))
}

fn handle_drop_database(daemon: &Daemon, args: &[Value]) -> Result<Value, String> {
    let cid = arg_str(args, 0)?;
    let db_name = arg_str(args, 1)?;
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
    let mut tables: Vec<(String, Vec<String>)> = Vec::new();
    for (table, column) in columns {
        match tables.last_mut() {
            Some((name, columns)) if *name == table => columns.push(column),
            _ => tables.push((table, vec![column])),
        }
    }
    let tables: Vec<Value> = tables
        .into_iter()
        .map(|(name, columns)| serde_json::json!({ "name": name, "columns": columns }))
        .collect();
    Ok(Value::Array(tables))
}

fn run_command(daemon: &Daemon, req: &DaemonRequest) -> Result<Value, String> {
    let pool = &daemon.pool;
    pool.evict_idle();

    let a = &req.args;
    match req.command.as_str() {
        "list-connections" => handle_list_connections(),
        "test-connection" => handle_test_connection(arg_str(a, 0)?),
        "save-connection" => handle_save_connection(daemon, arg_str(a, 0)?),
        "delete-connection" => handle_delete_connection(daemon, arg_str(a, 0)?),
        "connect-connection" => handle_connect(daemon, arg_str(a, 0)?),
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
        "list-schema" => handle_list_schema(pool, arg_str(a, 0)?),
        "fetch-table" => handle_fetch_table(pool, a),
        "table-structure" => handle_table_structure(pool, a),
        "insert-row" => handle_insert_row(pool, a),
        "update-row" => handle_update_row(pool, a),
        "delete-row" => handle_delete_row(pool, a),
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

struct QueryRequest {
    query: PendingQuery,
    connection_id: String,
    database: String,
    sql: String,
    autocommit: bool,
}

/// Args: [connection_id, database, sql, session_id, autocommit]
fn begin_query(daemon: &Daemon, args: &[Value]) -> Result<QueryRequest, String> {
    let connection_id = arg_str(args, 0)?;
    let database = arg_str(args, 1)?;
    let sql = arg_str(args, 2)?;
    let session_id = arg_str(args, 3)?;
    let query = daemon.sessions.begin(session_id, connection_id, database)?;
    Ok(QueryRequest {
        query,
        connection_id: connection_id.to_string(),
        database: database.to_string(),
        sql: sql.to_string(),
        autocommit: args.get(4).and_then(Value::as_bool).unwrap_or(true),
    })
}

fn run_query(daemon: &Daemon, stdout: &Mutex<io::Stdout>, id: String, request: QueryRequest) {
    let started = SystemTime::now();
    let clock = Instant::now();
    let (result, transaction) = request
        .query
        .run(&daemon.pool, &request.sql, request.autocommit);
    let entry = HistoryEntry {
        time: started
            .duration_since(UNIX_EPOCH)
            .map_or(0, |d| d.as_millis() as i64),
        connection_id: request.connection_id,
        database: request.database,
        sql: request.sql,
        duration_ms: clock.elapsed().as_millis() as u64,
        status: match &result {
            Ok(_) => "ok",
            Err(QueryError::Cancelled(_)) => "stopped",
            Err(_) => "failed",
        }
        .to_string(),
        rows: result.as_ref().map_or(0, |r| r.rows_affected),
    };
    let result = result.map(query_result_payload).map_err(CommandError::from);
    let response = DaemonResponse {
        transaction: Some(transaction),
        ..DaemonResponse::from_result(id, result)
    };
    write_response(stdout, &response);
    if controls_transaction(&entry.sql) {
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

        let query = if request.command == "execute-query" {
            match begin_query(&daemon, &request.args) {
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
                let result = run_command(&daemon_w, &request).map_err(CommandError::from);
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
