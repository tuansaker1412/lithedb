mod common;

use std::time::Duration;

use common::{cancel_after, connect, run, scalar};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::session::{QueryError, TransactionState};

const ENDLESS: &str =
    "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n) SELECT count(*) FROM n";

struct TempDb(std::path::PathBuf);

impl TempDb {
    fn new(name: &str) -> Self {
        let path =
            std::env::temp_dir().join(format!("lithedb-session-{name}-{}.db", std::process::id()));
        std::fs::File::create(&path).expect("create sqlite file");
        Self(path)
    }

    fn config(&self) -> ConnectionConfig {
        ConnectionConfig {
            id: "sqlite".to_string(),
            name: "sqlite".to_string(),
            driver: DriverType::SQLite,
            host: String::new(),
            port: 0,
            username: String::new(),
            password: String::new(),
            database: self.0.to_string_lossy().into_owned(),
            ssl: false,
            options: Default::default(),
        }
    }
}

impl Drop for TempDb {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.0);
    }
}

#[tokio::test]
async fn sqlite_reports_rows_and_affected_counts_test() {
    let db = TempDb::new("counts");
    let driver = connect(&db.config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();

    let script = run(
        s,
        "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT); INSERT INTO t (name) VALUES ('a'), ('b')",
    )
    .await
    .expect("script");
    assert!(script.columns.is_empty());

    let updated = run(s, "UPDATE t SET name = 'c'").await.expect("update");
    assert_eq!((updated.rows_affected, updated.columns.len()), (2, 0));

    let empty = run(s, "SELECT id, name FROM t WHERE id < 0")
        .await
        .expect("empty select");
    assert_eq!(empty.columns, ["id", "name"]);
    assert_eq!(empty.rows_affected, 0);

    run(s, "ALTER TABLE t ADD COLUMN extra TEXT")
        .await
        .expect("alter");
    let after = run(s, "SELECT * FROM t").await.expect("select after alter");
    assert_eq!(after.columns.len(), 3);
}

#[tokio::test]
async fn sqlite_failed_statement_runs_once_test() {
    let db = TempDb::new("once");
    let driver = connect(&db.config()).await;
    driver
        .execute_query("CREATE TABLE log (n INTEGER); CREATE TABLE one (id INTEGER PRIMARY KEY)")
        .await
        .expect("create");

    let error = driver
        .execute_query(
            "INSERT INTO log VALUES (1); INSERT INTO one VALUES (1); INSERT INTO one VALUES (1)",
        )
        .await
        .expect_err("duplicate key");
    assert!(error.contains("UNIQUE"), "{error}");

    let count = driver
        .execute_query("SELECT count(*) FROM log")
        .await
        .expect("count");
    assert_eq!(count.rows[0][0].as_deref(), Some("1"));
}

#[tokio::test]
async fn sqlite_cancel_keeps_session_usable_test() {
    let db = TempDb::new("cancel");
    let driver = connect(&db.config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP TABLE kept (n INTEGER)")
        .await
        .expect("temp table");

    let (result, elapsed) = cancel_after(s, ENDLESS, Duration::from_millis(200)).await;
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    assert!(elapsed < Duration::from_secs(3), "{elapsed:?}");
    assert_eq!(scalar(s, "SELECT count(*) FROM kept").await, "0");
}

#[tokio::test]
async fn sqlite_truncates_large_results_test() {
    let db = TempDb::new("truncate");
    let driver = connect(&db.config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    let sql = "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n) SELECT x FROM n";
    let result = run(s, sql).await.expect("endless select");
    assert!(result.truncated);
    assert_eq!(result.rows.len(), 1000);
    assert_eq!(scalar(s, "SELECT 7").await, "7");
}

#[tokio::test]
async fn sqlite_manual_commit_test() {
    let db = TempDb::new("manual");
    let driver = connect(&db.config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TABLE t (id INTEGER PRIMARY KEY)")
        .await
        .expect("create");
    s.set_autocommit(false).await.expect("manual");
    run(s, "INSERT INTO t VALUES (1)").await.expect("insert");
    assert_eq!(s.transaction(), TransactionState::Open);
    assert!(s.set_autocommit(true).await.is_err());

    // Stopping a write makes SQLite roll the whole transaction back.
    let endless_write = "INSERT INTO t WITH RECURSIVE n(x) AS \
         (SELECT 10 UNION ALL SELECT x + 1 FROM n) SELECT x FROM n";
    let (stopped, _) = cancel_after(s, endless_write, Duration::from_millis(100)).await;
    assert!(matches!(stopped, Err(QueryError::Cancelled(_))));
    assert_eq!(s.transaction(), TransactionState::None);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");

    run(s, "INSERT INTO t VALUES (2)").await.expect("insert");
    run(s, "COMMIT").await.expect("commit");
    assert_eq!(s.transaction(), TransactionState::None);
    let columns = driver.list_all_columns("main").await.expect("columns");
    assert_eq!(columns.len(), 1);
    assert_eq!((&*columns[0].table, &*columns[0].column), ("t", "id"));
}

#[tokio::test]
async fn sqlite_shows_values_that_differ_from_the_column_type_test() {
    let db = TempDb::new("types");
    let driver = connect(&db.config()).await;
    let result = driver
        .execute_query(
            "CREATE TABLE t (a INTEGER, b REAL, c, d DATE, e BOOLEAN); \
             INSERT INTO t VALUES ('text', x'00ff', 1.5, 20240229, 1); \
             SELECT *, NULL, x'41' FROM t",
        )
        .await
        .expect("select");
    let row: Vec<_> = result.rows[0].iter().map(|v| v.as_deref()).collect();
    assert_eq!(
        row,
        [
            Some("text"),
            Some("0x00ff"),
            Some("1.5"),
            Some("20240229"),
            Some("true"),
            None,
            Some("0x41")
        ]
    );
}
