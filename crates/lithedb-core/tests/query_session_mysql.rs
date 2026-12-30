//! Requires a live server:
//! TEST_MYSQL_HOST=localhost TEST_MYSQL_PORT=3306 TEST_MYSQL_USER=root TEST_MYSQL_PASS=pass \
//!   TEST_MYSQL_DB=db cargo test -p lithedb-core --test query_session_mysql -- --ignored

mod common;

use std::time::Duration;

use common::{cancel_after, connect, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::driver::CellValue;
use lithedb_core::db::rows::{RowChange, TableQuery};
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
    assert_eq!(
        driver
            .save_rows(
                &table.into(),
                &[RowChange::Insert {
                    values: row.to_vec()
                }]
            )
            .await,
        Ok(1)
    );
    let change = [cell("name", "varchar", "b")];
    assert_eq!(
        driver
            .save_rows(
                &table.into(),
                &[RowChange::Update {
                    values: change.to_vec(),
                    keys: key.to_vec()
                }]
            )
            .await,
        Ok(1)
    );
    let data = driver
        .fetch_table_data(&table.into(), &TableQuery::sorted_by("id"), 0, 10)
        .await
        .expect("fetch");
    assert_eq!(data.rows[0][1].as_deref(), Some("b"));
    assert_eq!(
        driver
            .save_rows(&table.into(), &[RowChange::Delete { keys: key.to_vec() }])
            .await,
        Ok(1)
    );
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
    assert!(columns
        .iter()
        .any(|c| c.table == "threads" && c.column == "THREAD_ID"));
}

#[tokio::test]
#[ignore]
async fn mysql_reads_catalog_and_text_test() {
    let driver = connect(&config()).await;
    let table = "lithedb_catalog_test";
    let _ = driver
        .execute_query(&format!("DROP TABLE IF EXISTS {table}"))
        .await;
    driver
        .execute_query(&format!(
            "CREATE TABLE {table} (id INT PRIMARY KEY, raw VARBINARY(4), \
             label VARCHAR(20) COLLATE utf8mb4_bin, KEY label_index (label))"
        ))
        .await
        .expect("create");
    let database = config().database;
    let tables = driver.list_tables(&database).await.expect("tables");
    assert!(tables.contains(&table.to_string()), "{tables:?}");
    let columns = driver
        .list_columns(&database, &table.into())
        .await
        .expect("columns");
    assert_eq!(columns[1].data_type, "varbinary(4)");
    assert!(columns[0].is_primary_key);
    let indexes = driver
        .list_indexes(&database, &table.into())
        .await
        .expect("indexes");
    assert!(indexes.iter().any(|i| i.columns == ["label"]));

    driver
        .execute_query(&format!(
            "INSERT INTO {table} VALUES (1, 0xDEADBEEF, 'tiếng Việt')"
        ))
        .await
        .expect("insert");
    let expected = [
        Some("1".to_string()),
        Some("0xDEADBEEF".to_string()),
        Some("tiếng Việt".to_string()),
    ];
    let page = driver
        .fetch_table_data(&table.into(), &TableQuery::default(), 0, 10)
        .await
        .expect("page");
    assert_eq!(page.rows[0], expected);
    let result = driver
        .execute_query(&format!(
            "SELECT raw, label, CAST('-12:34:56' AS TIME) FROM {table}"
        ))
        .await
        .expect("select");
    let row: Vec<_> = result.rows[0]
        .iter()
        .flatten()
        .map(String::as_str)
        .collect();
    assert_eq!(row, ["0xdeadbeef", "tiếng Việt", "-12:34:56"]);
    driver
        .execute_query(&format!("DROP TABLE {table}"))
        .await
        .expect("drop");
}

#[tokio::test]
#[ignore]
async fn mysql_shows_every_type_test() {
    let driver = connect(&config()).await;
    let run = |sql: &'static str| {
        let driver = driver.clone();
        async move { driver.execute_query(sql).await.expect(sql) }
    };
    run("DROP TABLE IF EXISTS lithedb_types_test").await;
    run(
        "CREATE TABLE lithedb_types_test (a DECIMAL(20,5), b TIMESTAMP NULL, c JSON, d YEAR, \
         e BIT(9), f POINT, g BIGINT UNSIGNED, h TINYINT(1), i ENUM('x','y'), j SET('p','q'), \
         k TIME, l DATETIME(3), m DOUBLE, n LONGTEXT, o DATE)",
    )
    .await;
    run(
        "INSERT INTO lithedb_types_test VALUES (1.5, '2024-02-29 01:02:03', '{\"a\": 1}', 2024, \
         b'101', POINT(1, 2), 18446744073709551615, 1, 'y', 'p,q', '-12:34:56', \
         '2024-02-29 01:02:03.456', 2.25, '😀', '2024-02-29')",
    )
    .await;
    let row = run("SELECT * FROM lithedb_types_test").await.rows.remove(0);
    let row: Vec<&str> = row.iter().map(|v| v.as_deref().unwrap_or("NULL")).collect();
    assert_eq!(
        row,
        [
            "1.50000",
            "2024-02-29 01:02:03",
            "{\"a\": 1}",
            "2024",
            "0x5",
            "0x000000000101000000000000000000f03f0000000000000040",
            "18446744073709551615",
            "1",
            "y",
            "p,q",
            "-12:34:56",
            "2024-02-29 01:02:03.456",
            "2.25",
            "😀",
            "2024-02-29",
        ]
    );
    let null = run("SELECT CAST(NULL AS JSON), ''").await;
    assert_eq!(null.rows[0], [None, Some(String::new())]);
    run("DROP TABLE lithedb_types_test").await;
}
