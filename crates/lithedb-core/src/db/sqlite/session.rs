use super::*;

use std::sync::atomic::{AtomicBool, Ordering};

use sqlx::sqlite::SqliteConnection;
use sqlx::{ConnectOptions, Connection, Executor, Statement};

use crate::db::session::{
    check_autocommit_change, collect_rows, controls_transaction, is_plain_read, stream_rows,
    QueryCanceller, QueryError, QuerySession, RowSink, TransactionState,
};

/// SQLite checks for cancellation once per this many virtual machine instructions.
const PROGRESS_INTERVAL: i32 = 1000;

pub(super) struct SqliteSession {
    conn: SqliteConnection,
    canceller: Arc<SqliteCanceller>,
    autocommit: bool,
    transaction: TransactionState,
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
        Ok(Self {
            conn,
            canceller,
            autocommit: true,
            transaction: TransactionState::None,
        })
    }
}

impl SqliteSession {
    /// Asks SQLite, because some errors roll the whole transaction back.
    async fn read_transaction(&mut self) -> Result<TransactionState, QueryError> {
        let mut handle = self.conn.lock_handle().await?;
        // SAFETY: the lock keeps the connection open and idle during the call.
        let autocommit =
            unsafe { libsqlite3_sys::sqlite3_get_autocommit(handle.as_raw_handle().as_ptr()) };
        Ok(if autocommit == 0 {
            TransactionState::Open
        } else {
            TransactionState::None
        })
    }
}

#[async_trait]
impl QuerySession for SqliteSession {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError> {
        self.canceller.interrupted.store(false, Ordering::SeqCst);
        if !self.autocommit
            && !controls_transaction(sql)
            && self.transaction == TransactionState::None
        {
            self.conn.execute("BEGIN").await?;
        }
        let result = run_statement(&mut self.conn, sql, max_rows).await;
        if result
            .as_ref()
            .is_ok_and(|r| r.truncated && is_plain_read(sql))
        {
            // The worker keeps looking for the next row after its reader is gone. Interrupt it
            // and wait until it is idle, or an endless query would block this session.
            self.canceller.interrupted.store(true, Ordering::SeqCst);
            self.conn.ping().await?;
        }
        self.transaction = self.read_transaction().await?;
        result
    }

    async fn stream(&mut self, sql: &str, sink: &mut dyn RowSink) -> Result<(), QueryError> {
        self.canceller.interrupted.store(false, Ordering::SeqCst);
        let stream = (&mut self.conn).fetch_many(sqlx::query(sql));
        stream_rows!(stream, SqliteDriver::row_to_strings, sink);
        Ok(())
    }

    async fn set_autocommit(&mut self, enabled: bool) -> Result<(), QueryError> {
        if enabled != self.autocommit {
            check_autocommit_change(enabled, self.transaction)?;
            self.autocommit = enabled;
        }
        Ok(())
    }

    fn transaction(&self) -> TransactionState {
        self.transaction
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
