use std::collections::HashMap;
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread;
use std::time::{Duration, Instant};

use lithedb_core::config::settings;
use lithedb_core::db::driver::QueryResult;
use lithedb_core::db::session::{
    cancel_requested, run_cancellable, run_changes, QueryError, QuerySession, TransactionState,
};
use lithedb_core::state::runtime::runtime;
use tokio::sync::watch;

use crate::pool::ConnectionPool;

const CANCELLED: &str = "Query cancelled";
const CLOSE_TIMEOUT: Duration = Duration::from_secs(3);
/// A connection idle for longer than this is checked before it runs a statement.
const PING_AFTER: Duration = Duration::from_secs(30);

type Connection = (Box<dyn QuerySession>, Instant);

#[derive(Default)]
struct SessionState {
    running: Option<watch::Sender<bool>>,
    connection: Option<Connection>,
    closed: bool,
}

struct Session {
    connection_id: String,
    database: String,
    state: Mutex<SessionState>,
}

impl Session {
    fn lock(&self) -> MutexGuard<'_, SessionState> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn transaction(&self) -> TransactionState {
        self.lock()
            .connection
            .as_ref()
            .map_or(TransactionState::None, |(session, _)| session.transaction())
    }

    fn close(&self) {
        let mut state = self.lock();
        state.closed = true;
        if let Some(running) = &state.running {
            let _ = running.send(true);
        }
        close_in_background(state.connection.take());
    }
}

/// One dedicated database connection per SQL tab, so a slow query only blocks its own tab.
#[derive(Default)]
pub struct SessionRegistry {
    sessions: Mutex<HashMap<String, Arc<Session>>>,
}

/// A statement that has been registered and can be cancelled, but has not run yet.
pub struct PendingQuery {
    session: Arc<Session>,
    signal: watch::Receiver<bool>,
}

impl SessionRegistry {
    fn lock(&self) -> MutexGuard<'_, HashMap<String, Arc<Session>>> {
        self.sessions.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// Must be called on the thread that reads requests: a cancel request that arrives
    /// right after the query would otherwise find nothing to cancel.
    pub fn begin(
        &self,
        session_id: &str,
        connection_id: &str,
        database: &str,
    ) -> Result<PendingQuery, String> {
        let mut sessions = self.lock();
        if let Some(existing) = sessions.get(session_id).cloned() {
            if existing.lock().running.is_some() {
                return Err("A query is already running in this tab".to_string());
            }
            if existing.connection_id != connection_id || existing.database != database {
                if existing.transaction() != TransactionState::None {
                    return Err(
                        "Commit or roll back the open transaction before switching databases"
                            .to_string(),
                    );
                }
                sessions.remove(session_id);
                existing.close();
            }
        }
        let session = sessions
            .entry(session_id.to_string())
            .or_insert_with(|| {
                Arc::new(Session {
                    connection_id: connection_id.to_string(),
                    database: database.to_string(),
                    state: Mutex::default(),
                })
            })
            .clone();
        let (sender, signal) = watch::channel(false);
        session.lock().running = Some(sender);
        Ok(PendingQuery { session, signal })
    }

    pub fn cancel(&self, session_id: &str) -> bool {
        let Some(session) = self.lock().get(session_id).cloned() else {
            return false;
        };
        let state = session.lock();
        state
            .running
            .as_ref()
            .is_some_and(|running| running.send(true).is_ok())
    }

    pub fn close(&self, session_id: &str) {
        let session = self.lock().remove(session_id);
        if let Some(session) = session {
            session.close();
        }
    }

    pub fn close_connection(&self, connection_id: &str) {
        self.close_where(|session| session.connection_id == connection_id);
    }

    /// Closes idle tabs on a database that is about to be dropped. Running queries and open
    /// transactions are left alone, so the server refuses the drop instead of losing the user's work.
    pub fn close_idle_on_database(&self, connection_id: &str, database: &str) {
        self.close_where(|session| {
            session.connection_id == connection_id
                && session.database == database
                && session.lock().running.is_none()
                && session.transaction() == TransactionState::None
        });
    }

    pub fn close_all(&self) {
        self.close_where(|_| true);
    }

    fn close_where(&self, matches: impl Fn(&Session) -> bool) {
        let mut removed = Vec::new();
        self.lock().retain(|_, session| {
            let matched = matches(session);
            if matched {
                removed.push(session.clone());
            }
            !matched
        });
        for session in removed {
            session.close();
        }
    }
}

impl PendingQuery {
    pub fn run(
        self,
        pool: &ConnectionPool,
        sql: &str,
        autocommit: bool,
    ) -> (Result<QueryResult, QueryError>, TransactionState) {
        let connection = self.session.lock().connection.take();
        let (result, connection) = self.execute(pool, connection, sql, autocommit);
        let transaction = connection
            .as_ref()
            .map_or(TransactionState::None, |(session, _)| session.transaction());

        let mut state = self.session.lock();
        state.running = None;
        if state.closed {
            close_in_background(connection);
        } else {
            state.connection = connection;
        }
        (result, transaction)
    }

    /// Runs schema changes on a connection of their own, which is closed afterwards.
    pub fn run_changes(
        self,
        pool: &ConnectionPool,
        statements: &[String],
        transactional: bool,
    ) -> Result<(), QueryError> {
        let mut session = self.ready_connection(pool, None)?;
        let result = runtime().block_on(run_changes(
            session.as_mut(),
            statements,
            transactional,
            self.signal.clone(),
        ));
        if !matches!(result, Err(QueryError::ConnectionLost(_))) {
            close_in_background(Some((session, Instant::now())));
        }
        result
    }

    fn execute(
        &self,
        pool: &ConnectionPool,
        connection: Option<Connection>,
        sql: &str,
        autocommit: bool,
    ) -> (Result<QueryResult, QueryError>, Option<Connection>) {
        let mut session = match self.ready_connection(pool, connection) {
            Ok(session) => session,
            Err(error) => return (Err(error), None),
        };
        let result = runtime().block_on(async {
            session.set_autocommit(autocommit).await?;
            run_cancellable(
                session.as_mut(),
                sql,
                settings::max_query_rows(),
                self.signal.clone(),
            )
            .await
        });
        match result {
            Err(QueryError::Cancelled(_)) if *self.signal.borrow() => (
                Err(QueryError::Cancelled(CANCELLED.to_string())),
                Some((session, Instant::now())),
            ),
            // Stopped by the server, for example by a statement timeout.
            Err(QueryError::Cancelled(message)) => (
                Err(QueryError::Failed(message)),
                Some((session, Instant::now())),
            ),
            Err(error @ QueryError::ConnectionLost(_)) => (Err(error), None),
            other => (other, Some((session, Instant::now()))),
        }
    }

    fn ready_connection(
        &self,
        pool: &ConnectionPool,
        connection: Option<Connection>,
    ) -> Result<Box<dyn QuerySession>, QueryError> {
        let cancelled = || QueryError::Cancelled(CANCELLED.to_string());
        let mut signal = self.signal.clone();

        if let Some((mut session, last_used)) = connection {
            if last_used.elapsed() < PING_AFTER {
                return Ok(session);
            }
            let alive = runtime().block_on(async {
                tokio::select! {
                    biased;
                    _ = cancel_requested(&mut signal) => Err(cancelled()),
                    result = session.ping() => Ok(result.is_ok()),
                }
            })?;
            if alive {
                return Ok(session);
            }
            // Reconnecting silently could run the rest of a transaction without the
            // transaction, so the user decides what to do next.
            return Err(QueryError::ConnectionLost(
                "The connection of this tab was lost, and the query was not run. Open \
                 transactions and temporary tables are gone. Run the query again to reconnect."
                    .to_string(),
            ));
        }

        let lease = pool
            .acquire(&self.session.connection_id, "", Some(self.signal.clone()))
            .map_err(|message| {
                if *self.signal.borrow() {
                    cancelled()
                } else {
                    QueryError::Failed(message)
                }
            })?;
        runtime().block_on(async {
            tokio::select! {
                biased;
                _ = cancel_requested(&mut signal) => Err(cancelled()),
                result = lease.open_session(&self.session.database) => {
                    result.map_err(QueryError::Failed)
                }
            }
        })
    }
}

fn close_in_background(connection: Option<Connection>) {
    if let Some((session, _)) = connection {
        thread::spawn(move || {
            runtime().block_on(async {
                let _ = tokio::time::timeout(CLOSE_TIMEOUT, session.close()).await;
            });
        });
    }
}
