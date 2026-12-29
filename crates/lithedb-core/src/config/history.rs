use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard};

use serde::{Deserialize, Serialize};

use crate::config::{paths, private_file};

const KEEP_ENTRIES: usize = 1000;
const TRIM_AT_ENTRIES: usize = 2000;
const MAX_SQL_BYTES: usize = 100_000;

static LOCK: Mutex<()> = Mutex::new(());

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct HistoryEntry {
    /// Milliseconds since the Unix epoch.
    pub time: i64,
    pub connection_id: String,
    pub database: String,
    pub sql: String,
    pub duration_ms: u64,
    /// `ok`, `failed` or `stopped`.
    pub status: String,
    pub rows: u64,
}

pub struct QueryHistory {
    path: PathBuf,
}

/// Statements that mention a password are never written to disk.
fn may_contain_secret(sql: &str) -> bool {
    let sql = sql.to_ascii_lowercase();
    ["password", "passwd", "passphrase", "identified by"]
        .iter()
        .any(|word| sql.contains(word))
}

fn parse(content: &str) -> Vec<HistoryEntry> {
    content
        .lines()
        .filter_map(|line| serde_json::from_str(line).ok())
        .collect()
}

impl QueryHistory {
    pub fn new() -> io::Result<Self> {
        Ok(Self {
            path: paths::prepare_config_file("query_history.jsonl")?,
        })
    }

    pub fn from_path(path: PathBuf) -> Self {
        Self { path }
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    fn lock() -> MutexGuard<'static, ()> {
        LOCK.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn read(&self) -> io::Result<String> {
        match fs::read(&self.path) {
            Ok(bytes) => Ok(String::from_utf8_lossy(&bytes).into_owned()),
            Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(String::new()),
            Err(error) => Err(error),
        }
    }

    pub fn append(&self, entry: &HistoryEntry) -> io::Result<()> {
        if may_contain_secret(&entry.sql) || entry.sql.len() > MAX_SQL_BYTES {
            return Ok(());
        }
        let _guard = Self::lock();
        let line = serde_json::to_string(entry).map_err(io::Error::other)?;
        private_file::open_append(&self.path)?.write_all(format!("{line}\n").as_bytes())
    }

    /// Newest entries first, limited to those whose SQL contains `search`.
    pub fn list(&self, search: &str, limit: usize) -> io::Result<Vec<HistoryEntry>> {
        let _guard = Self::lock();
        let content = self.read()?;
        if content.lines().count() > TRIM_AT_ENTRIES {
            let lines: Vec<&str> = content.lines().collect();
            let mut kept = lines[lines.len() - KEEP_ENTRIES..].join("\n");
            kept.push('\n');
            private_file::replace(&self.path, kept.as_bytes())?;
        }
        let search = search.trim().to_lowercase();
        Ok(parse(&content)
            .into_iter()
            .rev()
            .filter(|entry| search.is_empty() || entry.sql.to_lowercase().contains(&search))
            .take(limit)
            .collect())
    }

    pub fn clear(&self) -> io::Result<()> {
        let _guard = Self::lock();
        match fs::remove_file(&self.path) {
            Err(error) if error.kind() != io::ErrorKind::NotFound => Err(error),
            _ => Ok(()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn entry(sql: &str) -> HistoryEntry {
        HistoryEntry {
            time: 1,
            connection_id: "a".to_string(),
            database: "db".to_string(),
            sql: sql.to_string(),
            duration_ms: 2,
            status: "ok".to_string(),
            rows: 3,
        }
    }

    #[test]
    fn history_round_trip_test() {
        let path = std::env::temp_dir().join(format!("lithedb-history-{}", std::process::id()));
        let history = QueryHistory::from_path(path.clone());
        history.clear().unwrap();
        assert!(history.list("", 10).unwrap().is_empty());

        history.append(&entry("SELECT 1\nFROM a")).unwrap();
        history.append(&entry("SELECT 2")).unwrap();
        history
            .append(&entry("ALTER USER a WITH PASSWORD 'x'"))
            .unwrap();
        let listed = history.list("", 10).unwrap();
        assert_eq!(listed, [entry("SELECT 2"), entry("SELECT 1\nFROM a")]);
        assert_eq!(history.list("from A", 10).unwrap().len(), 1);
        assert_eq!(history.list("", 1).unwrap().len(), 1);

        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(
                fs::metadata(&path).unwrap().permissions().mode() & 0o777,
                0o600
            );
        }

        for _ in 0..TRIM_AT_ENTRIES {
            history.append(&entry("SELECT 3")).unwrap();
        }
        history.list("", 1).unwrap();
        assert_eq!(history.list("", 9999).unwrap().len(), KEEP_ENTRIES);
        history.clear().unwrap();
        assert!(!path.exists());
    }
}
