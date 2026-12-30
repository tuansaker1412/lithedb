use std::future::Future;
use std::pin::Pin;
use std::sync::Arc;
use std::time::Duration;

use async_trait::async_trait;
use serde::Serialize;
use tokio::sync::watch;
use tokio::time::{sleep, timeout};

use super::driver::QueryResult;

/// How long to wait for the server to confirm a cancellation before giving up on the connection.
const CANCEL_GRACE: Duration = Duration::from_secs(5);
/// Repeating covers a request that lands just before the statement starts on the server.
const CANCEL_RETRY: Duration = Duration::from_millis(500);
const CANCEL_FLUSH: Duration = Duration::from_secs(2);
/// How long a truncated result may keep streaming before a plain read is stopped on the server.
pub(crate) const DRAIN_GRACE: Duration = Duration::from_secs(1);
/// A fast server keeps the socket readable, so the read loop must yield by itself for
/// timers and cancellation requests to be noticed.
pub(crate) const YIELD_EVERY: u32 = 256;
pub(crate) const STOP_TIMEOUT: Duration = Duration::from_secs(5);

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum QueryError {
    Failed(String),
    Cancelled(String),
    ConnectionLost(String),
}

impl QueryError {
    pub fn into_message(self) -> String {
        match self {
            Self::Failed(message) | Self::Cancelled(message) | Self::ConnectionLost(message) => {
                message
            }
        }
    }
}

impl From<sqlx::Error> for QueryError {
    fn from(error: sqlx::Error) -> Self {
        let message = error.to_string();
        match &error {
            sqlx::Error::Database(db) => match db.code().as_deref() {
                // PostgreSQL query_canceled, MySQL ER_QUERY_INTERRUPTED, SQLite SQLITE_INTERRUPT.
                Some("57014" | "70100" | "9") => Self::Cancelled(message),
                Some("57P01" | "57P02" | "57P03") => Self::ConnectionLost(message),
                _ => Self::Failed(message),
            },
            sqlx::Error::Io(_)
            | sqlx::Error::Tls(_)
            | sqlx::Error::Protocol(_)
            | sqlx::Error::PoolClosed
            | sqlx::Error::WorkerCrashed => Self::ConnectionLost(message),
            _ => Self::Failed(message),
        }
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum TransactionState {
    #[default]
    None,
    Open,
    /// PostgreSQL only: an error aborted the transaction and only a rollback can end it.
    Failed,
}

#[async_trait]
pub trait QueryCanceller: Send + Sync {
    /// Asks the server to stop whatever statement the session is running.
    async fn cancel(&self) -> Result<(), String>;
}

/// Receives the rows of a result one by one, so its size does not matter.
pub trait RowSink: Send {
    fn row(&mut self, values: Vec<Option<String>>) -> Result<(), String>;
}

/// A dedicated database connection whose state survives between statements.
#[async_trait]
pub trait QuerySession: Send {
    async fn run(&mut self, sql: &str, max_rows: u64) -> Result<QueryResult, QueryError>;
    /// Passes every row to `sink`. After an error from the sink the session must be closed.
    async fn stream(&mut self, sql: &str, sink: &mut dyn RowSink) -> Result<(), QueryError>;
    /// With auto-commit off, the next statement opens a transaction that stays open until
    /// the user commits or rolls back.
    async fn set_autocommit(&mut self, enabled: bool) -> Result<(), QueryError>;
    fn transaction(&self) -> TransactionState;
    async fn ping(&mut self) -> Result<(), String>;
    fn canceller(&self) -> Arc<dyn QueryCanceller>;
    async fn close(self: Box<Self>);
}

/// Resolves once cancellation is requested; never resolves if the sender goes away first.
pub async fn cancel_requested(signal: &mut watch::Receiver<bool>) {
    if signal.wait_for(|requested| *requested).await.is_err() {
        std::future::pending::<()>().await;
    }
}

pub async fn run_cancellable(
    session: &mut dyn QuerySession,
    sql: &str,
    max_rows: u64,
    signal: watch::Receiver<bool>,
) -> Result<QueryResult, QueryError> {
    let canceller = session.canceller();
    cancellable(canceller, session.run(sql, max_rows), signal).await
}

pub async fn stream_cancellable(
    session: &mut dyn QuerySession,
    sql: &str,
    sink: &mut dyn RowSink,
    signal: watch::Receiver<bool>,
) -> Result<(), QueryError> {
    let canceller = session.canceller();
    cancellable(canceller, session.stream(sql, sink), signal).await
}

type Running<'a, T> = Pin<Box<dyn Future<Output = Result<T, QueryError>> + Send + 'a>>;

async fn cancellable<T>(
    canceller: Arc<dyn QueryCanceller>,
    mut run: Running<'_, T>,
    mut signal: watch::Receiver<bool>,
) -> Result<T, QueryError> {
    tokio::select! {
        biased;
        result = &mut run => return result,
        _ = cancel_requested(&mut signal) => {}
    }

    let grace = sleep(CANCEL_GRACE);
    tokio::pin!(grace);
    loop {
        let mut request = canceller.cancel();
        tokio::select! {
            biased;
            result = &mut run => {
                // Let the request finish so it cannot hit the session's next statement.
                let _ = timeout(CANCEL_FLUSH, request).await;
                return result;
            }
            _ = &mut grace => break,
            _ = &mut request => {}
        }
        tokio::select! {
            biased;
            result = &mut run => return result,
            _ = &mut grace => break,
            _ = sleep(CANCEL_RETRY) => {}
        }
    }
    Err(QueryError::ConnectionLost(
        "The server did not confirm the cancellation, so the connection was closed. \
         The statement may still be running on the server."
            .to_string(),
    ))
}

/// Runs schema changes in order, each exactly once.
///
/// With `transactional` set they are one transaction, so either all of them apply or none.
pub async fn run_changes(
    session: &mut dyn QuerySession,
    statements: &[String],
    transactional: bool,
    signal: watch::Receiver<bool>,
) -> Result<(), QueryError> {
    session.set_autocommit(!transactional).await?;
    let mut result = Ok(());
    for (index, sql) in statements.iter().enumerate() {
        result = run_cancellable(session, sql, 0, signal.clone())
            .await
            .map(|_| ());
        if let (Err(QueryError::Failed(message)), false, 1..) = (&result, transactional, index) {
            result = Err(QueryError::Failed(format!(
                "{message}\n\nThe first {index} of {} statements were already applied.",
                statements.len()
            )));
        }
        if result.is_err() {
            break;
        }
    }
    if !transactional {
        return result;
    }
    finish_transaction(session, result, &signal).await
}

/// Commits after a success and rolls back after a failure or a late cancellation.
pub(crate) async fn finish_transaction(
    session: &mut dyn QuerySession,
    mut result: Result<(), QueryError>,
    signal: &watch::Receiver<bool>,
) -> Result<(), QueryError> {
    if result.is_ok() {
        result = if *signal.borrow() {
            Err(QueryError::Cancelled("Cancelled".to_string()))
        } else {
            session.run("COMMIT", 0).await.map(|_| ())
        };
    }
    let lost = matches!(result, Err(QueryError::ConnectionLost(_)));
    if result.is_err() && !lost && session.transaction() != TransactionState::None {
        session.run("ROLLBACK", 0).await?;
    }
    result
}

fn skip_line(chars: &mut impl Iterator<Item = char>) {
    for next in chars.by_ref() {
        if next == '\n' {
            break;
        }
    }
}

fn words(sql: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut chars = sql.chars().peekable();
    let mut word = String::new();
    while let Some(c) = chars.next() {
        if c.is_alphanumeric() || c == '_' {
            word.push(c.to_ascii_lowercase());
            continue;
        }
        if !word.is_empty() {
            out.push(std::mem::take(&mut word));
        }
        match (c, chars.peek()) {
            ('-', Some('-')) => skip_line(&mut chars),
            // MySQL comment; elsewhere `#` is a PostgreSQL operator.
            ('#', _) if out.is_empty() => skip_line(&mut chars),
            ('/', Some('*')) => {
                chars.next();
                let mut previous = ' ';
                for next in chars.by_ref() {
                    if previous == '*' && next == '/' {
                        break;
                    }
                    previous = next;
                }
            }
            _ => {}
        }
    }
    if !word.is_empty() {
        out.push(word);
    }
    out
}

pub(crate) fn first_keyword(sql: &str) -> String {
    words(sql).into_iter().next().unwrap_or_default()
}

/// True only when stopping the statement early cannot undo changes the user asked for.
/// Errs on the side of false: a column named `update` also disables early stopping.
pub(crate) fn is_plain_read(sql: &str) -> bool {
    let words = words(sql);
    matches!(
        words.first().map(String::as_str),
        Some("select" | "table" | "values" | "with" | "show")
    ) && !words.iter().any(|word| {
        matches!(
            word.as_str(),
            "insert" | "update" | "delete" | "merge" | "replace" | "into" | "call"
        )
    })
}

pub fn controls_transaction(sql: &str) -> bool {
    matches!(
        first_keyword(sql).as_str(),
        "begin" | "start" | "commit" | "end" | "abort" | "rollback"
    )
}

pub(crate) fn check_autocommit_change(
    enabled: bool,
    transaction: TransactionState,
) -> Result<(), QueryError> {
    if enabled && transaction != TransactionState::None {
        return Err(QueryError::Failed(
            "Commit or roll back the open transaction before turning auto-commit on.".to_string(),
        ));
    }
    Ok(())
}

/// Refuses statements that would lift the read-only mode of a session. The server refuses the
/// writes themselves. This prevents accidents; it is no replacement for database permissions.
pub(crate) fn check_read_only(sql: &str) -> Result<(), QueryError> {
    let words = words(sql);
    let first = words.first().map(String::as_str).unwrap_or_default();
    let has = |name: &str| words.iter().any(|word| word == name);
    let switches = ["transaction_read_only", "tx_read_only", "query_only"]
        .iter()
        .any(|name| words.iter().any(|word| word.ends_with(name)));
    let read_write = words
        .windows(2)
        .any(|pair| pair[0] == "read" && pair[1] == "write");
    let lifts = match first {
        "show" => false,
        "set" | "begin" | "start" => switches || read_write || has("global") || has("persist"),
        "reset" | "discard" => has("all"),
        _ => switches,
    };
    if lifts {
        return Err(QueryError::Failed(READ_ONLY.to_string()));
    }
    Ok(())
}

pub const READ_ONLY: &str =
    "This connection is read-only. Turn that off in the connection settings to make changes.";

/// MySQL statements that commit the open transaction on their own.
pub(crate) fn commits_implicitly(sql: &str) -> bool {
    let words = words(sql);
    let word = |index: usize| words.get(index).map(String::as_str);
    match word(0) {
        Some("create" | "drop") => word(1) != Some("temporary"),
        Some("alter" | "truncate" | "rename" | "grant" | "revoke") => true,
        _ => false,
    }
}

/// Tracks explicit transactions from the statements the user runs.
pub(crate) fn transaction_after(sql: &str, open: bool) -> bool {
    let words = words(sql);
    let has = |word: &str| words.iter().any(|w| w == word);
    match words.first().map(String::as_str) {
        Some("begin" | "start") => true,
        Some("commit" | "end" | "abort") => has("chain") && !has("no"),
        Some("rollback") if has("to") => open,
        Some("rollback") => has("chain") && !has("no"),
        _ => open,
    }
}

/// Runs one statement exactly once and collects at most `$max_rows` rows.
///
/// `$columns` are the column names known from preparing the statement, so an empty
/// SELECT still reports its headers. With `$stop` set, a truncated result is read to
/// its end so the connection is ready for the next statement; the canceller inside
/// is used to stop plain reads that would stream for too long.
macro_rules! collect_rows {
    ($stream:expr, $columns:expr, $max_rows:expr, $row_to_strings:path, $stop:expr) => {{
        let start = std::time::Instant::now();
        let mut stream = $stream;
        let mut columns: Vec<String> = $columns;
        let mut rows: Vec<Vec<Option<String>>> = Vec::new();
        let mut affected: u64 = 0;
        let mut truncated = false;

        while let Some(item) = stream.try_next().await? {
            match item {
                sqlx::Either::Left(done) => affected += done.rows_affected(),
                sqlx::Either::Right(row) => {
                    if rows.len() as u64 >= $max_rows {
                        truncated = true;
                        break;
                    }
                    if rows.is_empty() {
                        columns = row.columns().iter().map(|c| c.name().to_string()).collect();
                    }
                    rows.push($row_to_strings(&row));
                    if rows.len() as u32 % $crate::db::session::YIELD_EVERY == 0 {
                        tokio::task::yield_now().await;
                    }
                }
            }
        }
        let execution_time_ms = start.elapsed().as_millis();

        let stop: Option<Option<&dyn $crate::db::session::QueryCanceller>> = $stop;
        if let (true, Some(canceller)) = (truncated, stop) {
            let drain_start = std::time::Instant::now();
            let mut stopped = false;
            let mut skipped: u32 = 0;
            loop {
                match stream.try_next().await {
                    Ok(Some(_)) => {}
                    Ok(None) => break,
                    Err(_) if stopped => break,
                    Err(error) => return Err(error.into()),
                }
                skipped = skipped.wrapping_add(1);
                if skipped % $crate::db::session::YIELD_EVERY != 0 {
                    continue;
                }
                tokio::task::yield_now().await;
                if stopped || drain_start.elapsed() < $crate::db::session::DRAIN_GRACE {
                    continue;
                }
                if let Some(canceller) = canceller {
                    stopped = true;
                    let _ =
                        tokio::time::timeout($crate::db::session::STOP_TIMEOUT, canceller.cancel())
                            .await;
                }
            }
        }

        let rows_affected = if columns.is_empty() {
            affected
        } else {
            rows.len() as u64
        };
        QueryResult {
            columns,
            rows,
            rows_affected,
            execution_time_ms,
            truncated,
        }
    }};
}
pub(crate) use collect_rows;

macro_rules! stream_rows {
    ($stream:expr, $row_to_strings:path, $sink:expr) => {{
        let mut stream = $stream;
        let mut count: u32 = 0;
        while let Some(item) = stream.try_next().await? {
            let sqlx::Either::Right(row) = item else {
                continue;
            };
            $sink
                .row($row_to_strings(&row))
                .map_err(QueryError::Failed)?;
            count = count.wrapping_add(1);
            if count % $crate::db::session::YIELD_EVERY == 0 {
                tokio::task::yield_now().await;
            }
        }
    }};
}
pub(crate) use stream_rows;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plain_read_detection_test() {
        assert!(is_plain_read("SELECT * FROM t"));
        assert!(is_plain_read("-- note\n/* x */ (select 1)"));
        assert!(is_plain_read("WITH a AS (SELECT 1) SELECT * FROM a"));
        assert!(!is_plain_read(
            "WITH a AS (DELETE FROM t RETURNING *) SELECT * FROM a"
        ));
        assert!(!is_plain_read("UPDATE t SET a = 1 RETURNING *"));
        assert!(!is_plain_read("SELECT * INTO b FROM a"));
        assert!(!is_plain_read(""));
    }

    #[test]
    fn transaction_tracking_test() {
        assert!(transaction_after("BEGIN", false));
        assert!(transaction_after("start transaction", false));
        assert!(transaction_after("SELECT 1", true));
        assert!(transaction_after("ROLLBACK TO SAVEPOINT a", true));
        assert!(!transaction_after("ROLLBACK", true));
        assert!(!transaction_after("COMMIT", true));
        assert!(transaction_after("COMMIT AND CHAIN", true));
    }

    #[test]
    fn first_keyword_skips_comments_test() {
        assert_eq!(first_keyword("-- c\n  USE app"), "use");
        assert_eq!(first_keyword("/* use */ select 1"), "select");
    }

    #[test]
    fn read_only_mode_cannot_be_lifted_test() {
        for sql in [
            "SET SESSION TRANSACTION READ WRITE",
            "begin read write",
            "SET default_transaction_read_only = off",
            "SELECT set_config('transaction_read_only', 'off', false)",
            "RESET ALL",
            "PRAGMA query_only = 0",
            "SET @@session.transaction_read_only = 0",
        ] {
            assert!(check_read_only(sql).is_err(), "{sql}");
        }
        for sql in [
            "SELECT 'read write'",
            "BEGIN",
            "SHOW transaction_read_only",
            "RESET ROLE",
        ] {
            assert!(check_read_only(sql).is_ok(), "{sql}");
        }
    }
}
