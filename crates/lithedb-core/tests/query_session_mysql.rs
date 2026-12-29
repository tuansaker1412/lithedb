//! Requires a live server:
//! TEST_MYSQL_HOST=localhost TEST_MYSQL_PORT=3306 TEST_MYSQL_USER=root TEST_MYSQL_PASS=pass \
//!   TEST_MYSQL_DB=db cargo test -p lithedb-core --test query_session_mysql -- --ignored

mod common;

use std::time::Duration;

use common::{cancel_after, connect, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::driver::CellValue;
use lithedb_core::db::session::{QueryError, TransactionState};

const SLOW: &str = "SELECT count(*) FROM information_schema.columns a \
     CROSS JOIN information_schema.columns b CROSS JOIN information_schema.columns c";

fn config() -> ConnectionConfig {
    server_config(DriverType::MySQL, "TEST_MYSQL", 3306)
}

#[tokio::test]
#[ignore]
async fn mysql_failed_statement_runs_once_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(
        s,
        "CREATE TEMPORARY TABLE one (id INT PRIMARY KEY AUTO_INCREMENT, k INT UNIQUE)",
    )
    .await
    .expect("create");
    run(s, "INSERT INTO one (k) VALUES (1)")
        .await
        .expect("insert");
    let error = run(s, "INSERT INTO one (k) VALUES (1)")
        .await
        .expect_err("duplicate key");
    assert!(error.into_message().contains("Duplicate entry"));

    run(s, "INSERT INTO one (k) VALUES (2)")
        .await
        .expect("insert");
    // InnoDB burns one id per failed attempt, so a second run would make this 4.
    assert_eq!(scalar(s, "SELECT max(id) FROM one").await, "3");
}

#[tokio::test]
#[ignore]
async fn mysql_reports_rows_and_affected_counts_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMPORARY TABLE t (id INT)")
        .await
        .expect("create");
    let inserted = run(s, "INSERT INTO t VALUES (1), (2), (3)")
        .await
        .expect("insert");
    assert_eq!((inserted.rows_affected, inserted.columns.len()), (3, 0));
    let empty = run(s, "SELECT id FROM t WHERE id < 0")
        .await
        .expect("select");
    assert_eq!(empty.columns, ["id"]);
}

#[tokio::test]
#[ignore]
async fn mysql_cancel_keeps_session_usable_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    let id = scalar(s, "SELECT CONNECTION_ID()").await;
    let (result, elapsed) = cancel_after(s, SLOW, Duration::from_millis(300)).await;
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    assert!(elapsed < Duration::from_secs(3), "{elapsed:?}");
    assert_eq!(scalar(s, "SELECT CONNECTION_ID()").await, id);
}

#[tokio::test]
#[ignore]
async fn mysql_session_keeps_transaction_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMPORARY TABLE t (id INT)")
        .await
        .expect("create");
    run(s, "START TRANSACTION").await.expect("start");
    run(s, "INSERT INTO t VALUES (1)").await.expect("insert");
    let huge = run(
        s,
        "SELECT a.column_name FROM information_schema.columns a \
         CROSS JOIN information_schema.columns b",
    )
    .await
    .expect("huge select");
    assert!(huge.truncated);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "1");
    run(s, "ROLLBACK").await.expect("rollback");
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");
}

#[tokio::test]
#[ignore]
async fn mysql_rejects_use_and_missing_database_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    assert!(run(session.as_mut(), "USE mysql").await.is_err());
    let error = driver
        .open_session("lithedb_no_such_database")
        .await
        .err()
        .expect("must not fall back to another database");
    assert!(error.contains("Unknown database"), "{error}");
}

#[tokio::test]
#[ignore]
async fn mysql_row_crud_test() {
    let driver = connect(&config()).await;
    let cell = |column: &str, data_type: &str, value: &str| CellValue {
        column: column.to_string(),
        data_type: data_type.to_string(),
        value: Some(value.to_string()),
    };
    let table = "lithedb_crud_test";
    let _ = driver
        .execute_query(&format!("DROP TABLE IF EXISTS {table}"))
        .await;
    driver
        .execute_query(&format!(
            "CREATE TABLE {table} (id INT PRIMARY KEY, name VARCHAR(20))"
        ))
        .await
        .expect("create");
    let key = [cell("id", "int", "1")];
    let row = [cell("id", "int", "1"), cell("name", "varchar", "a")];
    assert_eq!(driver.insert_row(table, &row).await, Ok(1));
    let change = [cell("name", "varchar", "b")];
    assert_eq!(driver.update_row(table, &change, &key).await, Ok(1));
    let data = driver
        .fetch_table_data(table, 0, 10, Some(("id", true)))
        .await
        .expect("fetch");
    assert_eq!(data.rows[0][1].as_deref(), Some("b"));
    assert_eq!(driver.delete_row(table, &key).await, Ok(1));
    driver
        .execute_query(&format!("DROP TABLE {table}"))
        .await
        .expect("drop");
}

#[tokio::test]
#[ignore]
async fn mysql_manual_commit_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMPORARY TABLE t (id INT PRIMARY KEY)")
        .await
        .expect("create");
    s.set_autocommit(false).await.expect("manual");
    run(s, "INSERT INTO t VALUES (1)").await.expect("insert");
    assert_eq!(s.transaction(), TransactionState::Open);
    assert!(s.set_autocommit(true).await.is_err());
    run(s, "ROLLBACK").await.expect("rollback");
    assert_eq!(s.transaction(), TransactionState::None);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");

    run(s, "INSERT INTO t VALUES (2)").await.expect("insert");
    run(s, "COMMIT").await.expect("commit");
    // DDL commits on its own, and later statements must still wait for a commit.
    run(s, "INSERT INTO t VALUES (3)").await.expect("insert");
    run(s, "DROP TABLE IF EXISTS lithedb_missing")
        .await
        .expect("ddl");
    assert_eq!(s.transaction(), TransactionState::None);
    run(s, "INSERT INTO t VALUES (4)").await.expect("insert");
    run(s, "ROLLBACK").await.expect("rollback");
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "2");
}

#[tokio::test]
#[ignore]
async fn mysql_lists_columns_for_completion_test() {
    let driver = connect(&config()).await;
    let columns = driver
        .list_all_columns("performance_schema")
        .await
        .expect("columns");
    assert!(columns.contains(&("threads".to_string(), "THREAD_ID".to_string())));
}
