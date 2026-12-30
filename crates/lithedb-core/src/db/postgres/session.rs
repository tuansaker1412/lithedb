use super::*;

use sqlx::postgres::PgConnection;
use sqlx::{ConnectOptions, Connection, Executor, Statement};

use crate::db::session::{
    check_autocommit_change, check_read_only, collect_rows, controls_transaction, is_plain_read,
    stream_rows, QueryCanceller, QueryError, QuerySession, RowSink, TransactionState,
};

const SAVEPOINT: &str = "lithedb_read";

pub(super) struct PgSession {
    conn: PgConnection,
    canceller: Arc<PgCanceller>,
    autocommit: bool,
    read_only: bool,
    transaction: TransactionState,
}

struct PgCanceller {
    options: PgConnectOptions,
    backend_pid: i32,
}

#[async_trait]
impl QueryCanceller for PgCanceller {
    async fn cancel(&self) -> Result<(), String> {
        let mut conn = self.options.connect().await.map_err(|e| e.to_string())?;
        sqlx::query("SELECT pg_cancel_backend($1)")
            .bind(self.backend_pid)
            .execute(&mut conn)
            .await
            .map_err(|e| e.to_string())?;
        let _ = conn.close().await;
        Ok(())
    }
}

impl PgSession {
    pub(super) async fn open(options: PgConnectOptions, read_only: bool) -> Result<Self, String> {
        let mut conn = options.connect().await.map_err(|e| e.to_string())?;
        let backend_pid = sqlx::query_scalar::<_, i32>("SELECT pg_backend_pid()")
            .fetch_one(&mut conn)
            .await
            .map_err(|e| e.to_string())?;
        if read_only {
            conn.execute(super::pool::READ_ONLY_SESSION)
                .await
                .map_err(|e| e.to_string())?;
        }
        Ok(Self {
            conn,
            read_only,
            canceller: Arc::new(PgCanceller {
                options,
                backend_pid,
            }),
            autocommit: true,
            transaction: TransactionState::None,
        })
    }
}

/// PREPARE TRANSACTION ends the transaction without a commit or rollback.
fn starts_with_prepare(sql: &str) -> bool {
    crate::db::session::first_keyword(sql) == "prepare"
}

impl PgSession {
    /// Stopping or failing a read would abort the user's transaction. The savepoint keeps
    /// the changes made before it.
    async fn run_guarded_read(
        &mut self,
        sql: &str,
        max_rows: u64,
    ) -> Result<QueryResult, QueryError> {
        self.conn
            .execute(format!("SAVEPOINT {SAVEPOINT}").as_str())
            .await?;
        let canceller = Some(self.canceller.as_ref() as &dyn QueryCanceller);
        let result = run_statement(&mut self.conn, sql, max_rows, Some(canceller)).await;
        if matches!(result, Err(QueryError::ConnectionLost(_))) {
            return result;
        }
        let release = format!("RELEASE SAVEPOINT {SAVEPOINT}");
        if self.conn.execute(release.as_str()).await.is_err() {
            self.conn
                .execute(format!("ROLLBACK TO SAVEPOINT {SAVEPOINT}").as_str())
                .await?;
            self.conn.execute(release.as_str()).await?;
        }
        result
    }

    /// Asks the server, because a failed COMMIT also ends the transaction. Outside of a
    /// transaction both functions return the start of this very statement. That only holds
    /// for the simple query protocol, so the SQL is sent as plain text.
    async fn probe_transaction(&mut self) -> Result<TransactionState, QueryError> {
        let probe = self
            .conn
            .fetch_one("SELECT now() <> statement_timestamp()")
            .await;
        match probe {
            Ok(row) if row.try_get::<bool, _>(0)? => Ok(TransactionState::Open),
            Ok(_) => Ok(TransactionState::None),
            Err(sqlx::Error::Database(error)) if error.code().as_deref() == Some("25P02") => {
                Ok(TransactionState::Failed)
            }
            Err(error) => Err(error.into()),
        }
    }
}

#[async_trait]
impl QuerySession for PgSession {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError> {
        if self.read_only {
            check_read_only(sql)?;
        }
        let control = controls_transaction(sql);
        if !self.autocommit && !control && self.transaction == TransactionState::None {
            self.conn.execute("BEGIN").await?;
            self.transaction = TransactionState::Open;
        }
        let result = if is_plain_read(sql) && self.transaction == TransactionState::Open {
            self.run_guarded_read(sql, max_rows).await
        } else {
            let canceller =
                is_plain_read(sql).then_some(self.canceller.as_ref() as &dyn QueryCanceller);
            run_statement(&mut self.conn, sql, max_rows, Some(canceller)).await
        };
        let lost = matches!(result, Err(QueryError::ConnectionLost(_)));
        let may_have_ended = result.is_err() && self.transaction != TransactionState::None;
        if !lost && (control || may_have_ended || starts_with_prepare(sql)) {
            self.transaction = self.probe_transaction().await?;
        }
        result
    }

    async fn stream(&mut self, sql: &str, sink: &mut dyn RowSink) -> Result<(), QueryError> {
        let stream = (&mut self.conn).fetch_many(sql);
        stream_rows!(stream, PostgresDriver::row_to_strings, sink);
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
    conn: &mut PgConnection,
    sql: &str,
    max_rows: u64,
    stop: Option<Option<&dyn QueryCanceller>>,
) -> Result<QueryResult, QueryError> {
    // A cached plan would fail after the user alters the table it reads.
    conn.clear_cached_statements().await?;
    let columns = (&mut *conn)
        .prepare(sql)
        .await?
        .columns()
        .iter()
        .map(|c| c.name().to_string())
        .collect();
    // Sent as plain text, the server returns every type as text, including types that sqlx
    // cannot decode and dates that would make it panic.
    let stream = (&mut *conn).fetch_many(sql);
    Ok(collect_rows!(
        stream,
        columns,
        max_rows,
        PostgresDriver::row_to_strings,
        stop
    ))
}
