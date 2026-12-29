use super::*;

use sqlx::postgres::PgConnection;
use sqlx::{ConnectOptions, Connection, Executor, Statement};

use crate::db::session::{
    collect_rows, is_plain_read, transaction_after, QueryCanceller, QueryError, QuerySession,
};

pub(super) struct PgSession {
    conn: PgConnection,
    canceller: Arc<PgCanceller>,
    in_transaction: bool,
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
    pub(super) async fn open(options: PgConnectOptions) -> Result<Self, String> {
        let mut conn = options.connect().await.map_err(|e| e.to_string())?;
        let backend_pid = sqlx::query_scalar::<_, i32>("SELECT pg_backend_pid()")
            .fetch_one(&mut conn)
            .await
            .map_err(|e| e.to_string())?;
        Ok(Self {
            conn,
            canceller: Arc::new(PgCanceller {
                options,
                backend_pid,
            }),
            in_transaction: false,
        })
    }
}

#[async_trait]
impl QuerySession for PgSession {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError> {
        // Cancelling inside an explicit transaction would abort the whole transaction.
        let stoppable = is_plain_read(sql) && !self.in_transaction;
        let canceller = stoppable.then_some(self.canceller.as_ref() as &dyn QueryCanceller);
        let result = run_statement(&mut self.conn, sql, max_rows, Some(canceller)).await?;
        self.in_transaction = transaction_after(sql, self.in_transaction);
        Ok(result)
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
    let stream = (&mut *conn).fetch_many(sqlx::query(sql));
    Ok(collect_rows!(
        stream,
        columns,
        max_rows,
        PostgresDriver::row_to_strings,
        stop
    ))
}
