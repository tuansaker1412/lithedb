use std::collections::HashMap;
use std::future::Future;
use std::ops::Deref;
use std::sync::{Arc, Mutex, MutexGuard, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

use lithedb_core::config::connection::{ConnectionConfig, ConnectionStore, DriverType};
use lithedb_core::db::session::cancel_requested;
use lithedb_core::ssh::{Tunnel, TunnelError};
use lithedb_core::state::app_state::AppState;
use lithedb_core::state::runtime::runtime;
use tokio::sync::watch;

use crate::tunnel;

pub const CANCELLED: &str = "Connection cancelled";
const CLOSE_TIMEOUT: Duration = Duration::from_secs(3);

/// Default idle timeout for pooled DB sessions (overridable via LITHEDB_POOL_IDLE_SECS).
fn pool_idle_timeout() -> Duration {
    static CACHED: OnceLock<Duration> = OnceLock::new();
    *CACHED.get_or_init(|| {
        std::env::var("LITHEDB_POOL_IDLE_SECS")
            .ok()
            .and_then(|v| v.parse::<u64>().ok())
            .map(Duration::from_secs)
            .unwrap_or(Duration::from_secs(300))
    })
}

/// Connection id and database; the configured database is stored as an empty string.
type PoolKey = (String, String);

struct PoolEntry {
    state: AppState,
    tunnel: Option<Arc<Tunnel>>,
    last_used: Mutex<Instant>,
}

/// Keeps a pooled connection alive for the duration of one command.
pub struct Lease(Arc<PoolEntry>);

impl PoolEntry {
    fn is_reachable(&self) -> bool {
        self.tunnel.as_ref().is_none_or(|tunnel| tunnel.is_alive())
    }
}

impl Deref for Lease {
    type Target = AppState;

    fn deref(&self) -> &AppState {
        &self.0.state
    }
}

impl Drop for Lease {
    fn drop(&mut self) {
        if let Ok(mut last_used) = self.0.last_used.lock() {
            *last_used = Instant::now();
        }
    }
}

#[derive(Default)]
struct PoolInner {
    entries: HashMap<PoolKey, Arc<PoolEntry>>,
    /// Bumped on disconnect so a connect that was already in flight is not kept.
    generations: HashMap<String, u64>,
    /// One per connection. SQL tabs use it too, so it stays open until the user disconnects.
    tunnels: HashMap<String, Arc<Tunnel>>,
}

/// Connected drivers, one per connection and database, so commands never switch the
/// database under each other. The lock is only held for map access, never during I/O.
#[derive(Default)]
pub struct ConnectionPool {
    inner: Mutex<PoolInner>,
}

impl ConnectionPool {
    fn lock(&self) -> MutexGuard<'_, PoolInner> {
        self.inner.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn take(&self, matches: impl Fn(&PoolKey, &Arc<PoolEntry>) -> bool) -> Vec<Arc<PoolEntry>> {
        let mut inner = self.lock();
        let keys: Vec<PoolKey> = inner
            .entries
            .iter()
            .filter(|(key, entry)| matches(key, entry))
            .map(|(key, _)| key.clone())
            .collect();
        keys.iter()
            .filter_map(|key| inner.entries.remove(key))
            .collect()
    }

    pub fn evict_idle(&self) {
        let timeout = pool_idle_timeout();
        if timeout.is_zero() {
            return;
        }
        let idle = self.take(|_, entry| {
            Arc::strong_count(entry) == 1
                && entry
                    .last_used
                    .lock()
                    .is_ok_and(|last_used| last_used.elapsed() > timeout)
        });
        close_in_background(idle);
    }

    /// Returns a driver connected to `database`, connecting first when needed.
    pub fn acquire(
        &self,
        connection_id: &str,
        database: &str,
        cancel: Option<watch::Receiver<bool>>,
    ) -> Result<Lease, String> {
        self.connect(connection_id, database, cancel, None)
            .map_err(|error| error.message)
    }

    /// Like `acquire`, and also accepts an SSH server whose key has the `trusted` fingerprint.
    pub fn connect(
        &self,
        connection_id: &str,
        database: &str,
        cancel: Option<watch::Receiver<bool>>,
        trusted: Option<&str>,
    ) -> Result<Lease, TunnelError> {
        let store = ConnectionStore::new().map_err(|e| e.to_string())?;
        let connections = store.load().map_err(|e| e.to_string())?;
        let mut config = connections
            .iter()
            .find(|c| c.id == connection_id)
            .cloned()
            .ok_or_else(|| format!("connection not found: {connection_id}"))?;
        let database = pool_database(&config, database);
        let key = (connection_id.to_string(), database.clone());

        let generation = {
            let mut inner = self.lock();
            if let Some(entry) = inner.entries.get(&key).cloned() {
                if entry.is_reachable() {
                    return Ok(Lease(entry));
                }
                inner.entries.remove(&key);
                close_in_background(vec![entry]);
            }
            inner.generations.get(connection_id).copied()
        };

        let password = store
            .load_password(connection_id)
            .map_err(|e| e.to_string())?;
        if !database.is_empty() {
            config.database = database;
        }
        let known = {
            let mut inner = self.lock();
            let tunnel = inner.tunnels.get(connection_id).cloned();
            tunnel.filter(|tunnel| {
                let alive = tunnel.is_alive();
                if !alive {
                    inner.tunnels.remove(connection_id);
                }
                alive
            })
        };
        let secret = match (&config.options.ssh, &known) {
            (Some(_), None) => store.load_ssh_secret(connection_id),
            _ => String::new(),
        };
        let state = AppState::new(connections);
        let tunnel = cancellable(cancel, async {
            let tunnel = match known {
                Some(tunnel) => Some(tunnel),
                None => tunnel::open(&config, &secret, trusted).await?.map(Arc::new),
            };
            let config = tunnel::through(tunnel.as_deref(), &config);
            state.connect(&config, &password).await?;
            Ok(tunnel)
        })?;

        let entry = Arc::new(PoolEntry {
            state,
            tunnel: tunnel.clone(),
            last_used: Mutex::new(Instant::now()),
        });
        let mut inner = self.lock();
        if inner.generations.get(connection_id).copied() != generation {
            drop(inner);
            close_in_background(vec![entry]);
            return Err(CANCELLED.to_string().into());
        }
        if let Some(tunnel) = tunnel {
            inner
                .tunnels
                .entry(connection_id.to_string())
                .or_insert(tunnel);
        }
        if let Some(existing) = inner.entries.get(&key).cloned() {
            drop(inner);
            close_in_background(vec![entry]);
            return Ok(Lease(existing));
        }
        inner.entries.insert(key, entry.clone());
        Ok(Lease(entry))
    }

    pub fn disconnect(&self, connection_id: &str) {
        let tunnel = {
            let mut inner = self.lock();
            *inner
                .generations
                .entry(connection_id.to_string())
                .or_default() += 1;
            inner.tunnels.remove(connection_id)
        };
        let entries = self.take(|(id, _), _| id == connection_id);
        if tunnel.is_none() && entries.is_empty() {
            return;
        }
        thread::spawn(move || {
            close_entries(entries);
            drop(tunnel);
        });
    }

    /// Closes the connections to one database and waits, so the database can be dropped.
    pub fn disconnect_database(&self, connection_id: &str, database: &str) {
        close_entries(self.take(|(id, db), _| id == connection_id && db == database));
    }

    pub fn disconnect_all(&self) {
        close_entries(self.take(|_, _| true));
        let tunnels = std::mem::take(&mut self.lock().tunnels);
        drop(tunnels);
    }
}

fn pool_database(config: &ConnectionConfig, database: &str) -> String {
    if config.driver == DriverType::SQLite || database == config.database {
        String::new()
    } else {
        database.to_string()
    }
}

fn cancellable<T>(
    cancel: Option<watch::Receiver<bool>>,
    connect: impl Future<Output = Result<T, TunnelError>>,
) -> Result<T, TunnelError> {
    runtime().block_on(async {
        let Some(mut cancel) = cancel else {
            return connect.await;
        };
        tokio::select! {
            biased;
            _ = cancel_requested(&mut cancel) => Err(CANCELLED.to_string().into()),
            result = connect => result,
        }
    })
}

fn close_entries(entries: Vec<Arc<PoolEntry>>) {
    if entries.is_empty() {
        return;
    }
    runtime().block_on(async {
        let close_all = async {
            for entry in &entries {
                entry.state.disconnect().await;
            }
        };
        let _ = tokio::time::timeout(CLOSE_TIMEOUT, close_all).await;
    });
}

fn close_in_background(entries: Vec<Arc<PoolEntry>>) {
    if !entries.is_empty() {
        thread::spawn(move || close_entries(entries));
    }
}
