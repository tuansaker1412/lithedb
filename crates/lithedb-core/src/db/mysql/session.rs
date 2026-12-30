use super::*;

use sqlx::mysql::{MySqlConnection, MySqlDatabaseError};
use sqlx::{ConnectOptions, Connection, Executor, Statement};

use crate::db::session::{
    check_autocommit_change, check_read_only, collect_rows, commits_implicitly,
    controls_transaction, first_keyword, is_plain_read, stream_rows, transaction_after,
    QueryCanceller, QueryError, QuerySession, RowSink, TransactionState,
};

const ER_UNSUPPORTED_PS: u16 = 1295;

pub(super) struct MySqlSession {
    conn: MySqlConnection,
    canceller: Arc<MySqlCanceller>,
    autocommit: bool,
    read_only: bool,
    transaction: TransactionState,
}

struct MySqlCanceller {
    options: MySqlConnectOptions,
    connection_id: u64,
}

#[async_trait]
impl QueryCanceller for MySqlCanceller {
    async fn cancel(&self) -> Result<(), String> {
        let mut conn = self.options.connect().await.map_err(|e| e.to_string())?;
        let sql = format!("KILL QUERY {}", self.connection_id);
        conn.execute(sql.as_str())
            .await
            .map_err(|e| e.to_string())?;
        let _ = conn.close().await;
        Ok(())
    }
}

impl MySqlSession {
    pub(super) async fn open(
        options: MySqlConnectOptions,
        read_only: bool,
    ) -> Result<Self, String> {
        let mut conn = options.connect().await.map_err(|e| e.to_string())?;
        let connection_id = sqlx::query_scalar::<_, u64>("SELECT CONNECTION_ID()")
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
            canceller: Arc::new(MySqlCanceller {
                options,
                connection_id,
            }),
            autocommit: true,
            transaction: TransactionState::None,
        })
    }
}

#[async_trait]
impl QuerySession for MySqlSession {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError> {
        if self.read_only {
            check_read_only(sql)?;
        }
        if first_keyword(sql) == "use" {
            return Err(QueryError::Failed(
                "USE is not supported here. Pick the database from the Database list.".to_string(),
            ));
        }
        let canceller =
            is_plain_read(sql).then_some(self.canceller.as_ref() as &dyn QueryCanceller);
        let result = run_statement(&mut self.conn, sql, max_rows, Some(canceller)).await;
        let open = self.transaction == TransactionState::Open;
        let open = match &result {
            _ if commits_implicitly(sql) => false,
            Err(_) => open,
            Ok(_) if self.autocommit || controls_transaction(sql) => transaction_after(sql, open),
            Ok(_) => true,
        };
        self.transaction = if open {
            TransactionState::Open
        } else {
            TransactionState::None
        };
        result
    }

    async fn stream(&mut self, sql: &str, sink: &mut dyn RowSink) -> Result<(), QueryError> {
        let stream = (&mut self.conn).fetch_many(sql);
        stream_rows!(stream, MySqlDriver::row_to_strings, sink);
        Ok(())
    }

    async fn set_autocommit(&mut self, enabled: bool) -> Result<(), QueryError> {
        if enabled != self.autocommit {
            check_autocommit_change(enabled, self.transaction)?;
            let sql = format!("SET autocommit = {}", u8::from(enabled));
            self.conn.execute(sql.as_str()).await?;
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
    conn: &mut MySqlConnection,
    sql: &str,
    max_rows: u64,
    stop: Option<Option<&dyn QueryCanceller>>,
) -> Result<QueryResult, QueryError> {
    conn.clear_cached_statements().await?;
    let columns = match (&mut *conn).prepare(sql).await {
        Ok(statement) => statement
            .columns()
            .iter()
            .map(|c| c.name().to_string())
            .collect(),
        // Statements such as START TRANSACTION cannot be prepared, only sent as text.
        Err(sqlx::Error::Database(error))
            if error
                .try_downcast_ref::<MySqlDatabaseError>()
                .is_some_and(|e| e.number() == ER_UNSUPPORTED_PS) =>
        {
            Vec::new()
        }
        Err(error) => return Err(error.into()),
    };
    // Sent as plain text, the server returns every type as text, including types that sqlx
    // cannot decode. Preparing never runs the statement, so it still runs only once.
    let stream = (&mut *conn).fetch_many(sql);
    Ok(collect_rows!(
        stream,
        columns,
        max_rows,
        MySqlDriver::row_to_strings,
        stop
    ))
}
