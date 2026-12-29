use super::*;

use std::sync::atomic::{AtomicBool, Ordering};

use sqlx::sqlite::SqliteConnection;
use sqlx::{ConnectOptions, Connection, Executor, Statement};

use crate::db::session::{collect_rows, is_plain_read, QueryCanceller, QueryError, QuerySession};

/// SQLite checks for cancellation once per this many virtual machine instructions.
const PROGRESS_INTERVAL: i32 = 1000;

pub(super) struct SqliteSession {
    conn: SqliteConnection,
    canceller: Arc<SqliteCanceller>,
}

#[derive(Default)]
struct SqliteCanceller {
    interrupted: AtomicBool,
}

#[async_trait]
impl QueryCanceller for SqliteCanceller {
    async fn cancel(&self) -> Result<(), String> {
        self.interrupted.store(true, Ordering::SeqCst);
        Ok(())
    }
}

impl SqliteSession {
    pub(super) async fn open(options: SqliteConnectOptions) -> Result<Self, String> {
        let mut conn = options.connect().await.map_err(|e| e.to_string())?;
        let canceller = Arc::new(SqliteCanceller::default());
        let watched = canceller.clone();
        conn.lock_handle()
            .await
            .map_err(|e| e.to_string())?
            .set_progress_handler(PROGRESS_INTERVAL, move || {
                !watched.interrupted.load(Ordering::SeqCst)
            });
        Ok(Self { conn, canceller })
    }
}

#[async_trait]
impl QuerySession for SqliteSession {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError> {
        self.canceller.interrupted.store(false, Ordering::SeqCst);
        let result = run_statement(&mut self.conn, sql, max_rows).await;
        let unfinished = match &result {
            Ok(result) => result.truncated && is_plain_read(sql),
            Err(_) => true,
        };
        if unfinished {
            // The sqlx 0.7 worker steps a statement again after reporting an error or losing
            // its reader. Keep it interrupted and wait until it is idle, or an endless query
            // would restart in the background and block this session.
            self.canceller.interrupted.store(true, Ordering::SeqCst);
            self.conn.ping().await?;
        }
        result
    }

    async fn ping(&mut self) -> Result<(), String> {
        self.conn.ping().await.map_err(|e| e.to_string())
    }

    fn canceller(&self) -> Arc<dyn QueryCanceller> {
        self.canceller.clone()
    }

    async fn close(self: Box<Self>) {
        let _ = self.conn.close().await;
    }
}

pub(super) async fn run_statement(
    conn: &mut SqliteConnection,
    sql: &str,
    max_rows: u64,
) -> Result<QueryResult, QueryError> {
    conn.clear_cached_statements().await?;
    // Preparing a script fails when a later statement needs a table created by an earlier
    // one, so a failure here only means the headers of an empty result are unknown.
    let columns = match (&mut *conn).prepare(sql).await {
        Ok(statement) => statement
            .columns()
            .iter()
            .map(|c| c.name().to_string())
            .collect(),
        Err(_) => Vec::new(),
    };
    let stream = (&mut *conn).fetch_many(sqlx::query(sql));
    Ok(collect_rows!(
        stream,
        columns,
        max_rows,
        SqliteDriver::row_to_strings,
        None
    ))
}
