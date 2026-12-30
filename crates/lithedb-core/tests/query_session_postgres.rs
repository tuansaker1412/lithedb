//! Requires a live server:
//! TEST_PG_HOST=localhost TEST_PG_PORT=5432 TEST_PG_USER=user TEST_PG_PASS=pass TEST_PG_DB=db \
//!   cargo test -p lithedb-core --test query_session_postgres -- --ignored

mod common;

use std::time::Duration;

use common::{cancel_after, connect, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::rows::TableQuery;
use lithedb_core::db::session::{QueryError, TransactionState};

fn config() -> ConnectionConfig {
    server_config(DriverType::PostgreSQL, "TEST_PG", 5432)
}

#[tokio::test]
#[ignore]
async fn postgres_failed_statement_runs_once_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP SEQUENCE runs").await.expect("sequence");

    let error = run(s, "SELECT nextval('runs'), 1 / (nextval('runs') - 2)")
        .await
        .expect_err("division by zero");
    assert_eq!(
        error,
        QueryError::Failed("error returned from database: division by zero".to_string())
    );
    assert_eq!(scalar(s, "SELECT last_value FROM runs").await, "2");
}

#[tokio::test]
#[ignore]
async fn postgres_reports_rows_and_affected_counts_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP TABLE t (id int)")
        .await
        .expect("create");

    let inserted = run(s, "INSERT INTO t SELECT generate_series(1, 5)")
        .await
        .expect("insert");
    assert_eq!((inserted.rows_affected, inserted.columns.len()), (5, 0));
    let empty = run(s, "SELECT id FROM t WHERE id < 0")
        .await
        .expect("select");
    assert_eq!(empty.columns, ["id"]);

    run(s, "SELECT * FROM t").await.expect("select");
    run(s, "ALTER TABLE t ADD COLUMN extra text")
        .await
        .expect("alter");
    let after = run(s, "SELECT * FROM t").await.expect("select after alter");
    assert_eq!(after.columns.len(), 2);
}

#[tokio::test]
#[ignore]
async fn postgres_cancel_keeps_session_usable_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    let pid = scalar(s, "SELECT pg_backend_pid()").await;

    let (result, elapsed) =
        cancel_after(s, "SELECT pg_sleep(60)", Duration::from_millis(300)).await;
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    assert!(elapsed < Duration::from_secs(3), "{elapsed:?}");
    assert_eq!(scalar(s, "SELECT pg_backend_pid()").await, pid);

    let (result, _) = cancel_after(s, "SELECT pg_sleep(60)", Duration::ZERO).await;
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
}

#[tokio::test]
#[ignore]
async fn postgres_truncation_never_discards_writes_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP TABLE t (id int)")
        .await
        .expect("create");

    let written = run(
        s,
        "INSERT INTO t SELECT generate_series(1, 300000) RETURNING id",
    )
    .await
    .expect("insert returning");
    assert!(written.truncated);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "300000");

    let start = std::time::Instant::now();
    let huge = run(s, "SELECT a.id, repeat('x', 200) FROM t a CROSS JOIN t b")
        .await
        .expect("huge select");
    assert!(huge.truncated);
    assert_eq!(scalar(s, "SELECT 7").await, "7");
    assert!(start.elapsed() < Duration::from_secs(10));
}

#[tokio::test]
#[ignore]
async fn postgres_session_keeps_transaction_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP TABLE t (id int)")
        .await
        .expect("create");
    run(s, "BEGIN").await.expect("begin");
    run(s, "INSERT INTO t VALUES (1)").await.expect("insert");
    let big = run(s, "SELECT generate_series(1, 200000)")
        .await
        .expect("select inside transaction");
    assert!(big.truncated);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "1");
    run(s, "ROLLBACK").await.expect("rollback");
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");
}

#[tokio::test]
#[ignore]
async fn postgres_missing_database_is_an_error_test() {
    let driver = connect(&config()).await;
    let error = driver
        .open_session("lithedb_no_such_database")
        .await
        .err()
        .expect("must not fall back to another database");
    assert!(error.contains("does not exist"), "{error}");
}

#[tokio::test]
#[ignore]
async fn postgres_manual_commit_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE TEMP TABLE t (id int PRIMARY KEY, parent int REFERENCES pg_temp.t DEFERRABLE INITIALLY DEFERRED)")
        .await
        .expect("create");
    s.set_autocommit(false).await.expect("manual");
    assert_eq!(s.transaction(), TransactionState::None);
    run(s, "INSERT INTO t VALUES (1)").await.expect("insert");
    assert_eq!(s.transaction(), TransactionState::Open);
    assert!(s.set_autocommit(true).await.is_err());

    // A failing, stopped or truncated read keeps the open transaction usable.
    run(s, "SELECT missing FROM t").await.expect_err("typo");
    assert_eq!(s.transaction(), TransactionState::Open);
    let (stopped, _) = cancel_after(s, "SELECT pg_sleep(60)", Duration::from_millis(200)).await;
    assert!(matches!(stopped, Err(QueryError::Cancelled(_))));
    assert_eq!(s.transaction(), TransactionState::Open);
    let start = std::time::Instant::now();
    let huge = run(
        s,
        "SELECT a FROM generate_series(1, 100000) a, generate_series(1, 100000) b",
    )
    .await
    .expect("huge");
    assert!(huge.truncated && start.elapsed() < Duration::from_secs(8));
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "1");

    run(s, "INSERT INTO t VALUES (1)")
        .await
        .expect_err("duplicate");
    assert_eq!(s.transaction(), TransactionState::Failed);
    run(s, "ROLLBACK").await.expect("rollback");
    assert_eq!(s.transaction(), TransactionState::None);
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");
    run(s, "COMMIT").await.expect("commit");

    // A deferred constraint makes COMMIT itself fail, which also ends the transaction.
    run(s, "INSERT INTO t VALUES (2, 99)")
        .await
        .expect("insert");
    run(s, "COMMIT").await.expect_err("deferred constraint");
    assert_eq!(s.transaction(), TransactionState::None);

    run(s, "INSERT INTO t VALUES (3)").await.expect("insert");
    run(s, "COMMIT").await.expect("commit");
    s.set_autocommit(true).await.expect("auto");
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "1");
    assert_eq!(s.transaction(), TransactionState::None);
    run(s, "BEGIN").await.expect("begin");
    assert_eq!(s.transaction(), TransactionState::Open);
}

#[tokio::test]
#[ignore]
async fn postgres_shows_plain_numerics_test() {
    let driver = connect(&config()).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    assert_eq!(
        scalar(s, "SELECT 1e20::numeric").await,
        "100000000000000000000"
    );
    assert_eq!(scalar(s, "SELECT 1e-12::numeric").await, "0.000000000001");
}

#[tokio::test]
#[ignore]
async fn postgres_results_match_table_view_for_every_type_test() {
    let driver = connect(&config()).await;
    let run = |sql: &'static str| {
        let driver = driver.clone();
        async move { driver.execute_query(sql).await.expect(sql) }
    };
    run("DROP TABLE IF EXISTS lithedb_types_test").await;
    run("DROP TYPE IF EXISTS lithedb_mood_test").await;
    run("CREATE TYPE lithedb_mood_test AS ENUM ('ok', 'sad')").await;
    run("CREATE TABLE lithedb_types_test AS SELECT \
         1::int2 a, 2::int8 b, 1.5::float4 c, 'Infinity'::float8 d, 1.50::numeric e, 'NaN'::numeric f, \
         true g, 'é'::text h, 'xyz'::char(3) i, 'infinity'::date j, '-infinity'::timestamp k, \
         '300000-01-01'::date l, '2024-02-29 01:02:03.4+07'::timestamptz m, '24:00'::time n, \
         '12:00+07'::timetz o, '1 mon -2 days'::interval p, gen_random_uuid() q, '{\"a\": 1}'::json r, \
         '{\"a\": [1]}'::jsonb s, '\\xdead'::bytea t, '10.0.0.0/8'::inet u, '{1,NULL}'::int[] v, \
         '101'::varbit w, 12.34::money x, '<a/>'::xml y, '(1,2)'::point z, '[1,5)'::int4range aa, \
         42::oid ab, 'sad'::lithedb_mood_test ac, 'a b'::tsvector ad")
    .await;
    // Casting to text, as the table view does, trims char padding and adds /32 to single
    // addresses, so the sample values avoid both.
    let view = driver
        .fetch_table_data(&"lithedb_types_test".into(), &TableQuery::default(), 0, 10)
        .await
        .expect("table view");
    let query = run("SELECT * FROM lithedb_types_test").await;
    assert_eq!(query.columns, view.columns);
    for (index, column) in query.columns.iter().enumerate() {
        assert!(query.rows[0][index].is_some(), "{column} is shown as NULL");
        assert_eq!(query.rows[0][index], view.rows[0][index], "{column}");
    }
    let null = run("SELECT NULL::int[], ''").await;
    assert_eq!(null.rows[0], [None, Some(String::new())]);
    run("DROP TABLE lithedb_types_test").await;
    run("DROP TYPE lithedb_mood_test").await;
}
