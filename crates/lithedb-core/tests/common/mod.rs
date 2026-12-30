#![allow(dead_code)]

use std::sync::Arc;
use std::time::{Duration, Instant};

use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::catalog::{DbObject, ObjectKind};
use lithedb_core::db::driver::{DatabaseDriver, QueryResult};
use lithedb_core::db::registry::DriverRegistry;
use lithedb_core::db::session::{run_cancellable, run_changes, QueryError, QuerySession};
use tokio::sync::watch;

pub const MAX_ROWS: u64 = 1000;

pub fn server_config(driver: DriverType, prefix: &str, default_port: u16) -> ConnectionConfig {
    let var = |name: &str| std::env::var(format!("{prefix}_{name}"));
    ConnectionConfig {
        id: "live-test".to_string(),
        name: "live-test".to_string(),
        driver,
        host: var("HOST").unwrap_or_else(|_| "localhost".to_string()),
        port: var("PORT").map_or(default_port, |p| p.parse().expect("port must be a number")),
        username: var("USER").unwrap_or_else(|_| panic!("{prefix}_USER must be set")),
        password: var("PASS").unwrap_or_default(),
        database: var("DB").unwrap_or_else(|_| panic!("{prefix}_DB must be set")),
        ssl: false,
        options: Default::default(),
    }
}

pub async fn connect(config: &ConnectionConfig) -> Arc<dyn DatabaseDriver> {
    let driver = DriverRegistry::create(&config.driver);
    driver.connect(config).await.expect("connect");
    driver
}

pub async fn run(session: &mut dyn QuerySession, sql: &str) -> Result<QueryResult, QueryError> {
    session.run(sql, MAX_ROWS).await
}

pub async fn scalar(session: &mut dyn QuerySession, sql: &str) -> String {
    run(session, sql).await.expect(sql).rows[0][0]
        .clone()
        .expect("non-null value")
}

/// Cancels `sql` after `delay` and returns its outcome and total run time.
pub async fn cancel_after(
    session: &mut dyn QuerySession,
    sql: &str,
    delay: Duration,
) -> (Result<QueryResult, QueryError>, Duration) {
    let (sender, signal) = watch::channel(false);
    let start = Instant::now();
    let cancel = async {
        tokio::time::sleep(delay).await;
        sender.send(true).expect("query already finished");
        std::future::pending::<()>().await;
    };
    let result = tokio::select! {
        result = run_cancellable(session, sql, MAX_ROWS, signal) => result,
        _ = cancel => unreachable!(),
    };
    (result, start.elapsed())
}

pub fn object(schema: &str, name: &str, kind: ObjectKind, detail: &str) -> DbObject {
    DbObject {
        schema: schema.to_string(),
        name: name.to_string(),
        kind,
        detail: detail.to_string(),
    }
}

/// Plans a change written as JSON, the way the bridge receives it.
pub async fn plan(
    driver: &dyn DatabaseDriver,
    change: serde_json::Value,
) -> Result<Vec<String>, String> {
    let change = serde_json::from_value(change).expect("change");
    driver.plan_change(&change).await
}

/// Runs statements as one schema change on a session of their own.
pub async fn apply(
    driver: &dyn DatabaseDriver,
    statements: &[String],
    transactional: bool,
) -> Result<(), QueryError> {
    let mut session = driver.open_session("").await.expect("session");
    let (_sender, signal) = watch::channel(false);
    run_changes(session.as_mut(), statements, transactional, signal).await
}

pub async fn change(
    driver: &dyn DatabaseDriver,
    transactional: bool,
    change: serde_json::Value,
) -> Vec<String> {
    let statements = plan(driver, change).await.expect("plan");
    apply(driver, &statements, transactional)
        .await
        .unwrap_or_else(|e| panic!("{statements:?}: {e:?}"));
    statements
}
