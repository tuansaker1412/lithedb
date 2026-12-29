//! Requires a live server:
//! TEST_MYSQL_HOST=localhost TEST_MYSQL_PORT=3306 TEST_MYSQL_USER=root TEST_MYSQL_PASS=pass \
//!   TEST_MYSQL_DB=db cargo test -p lithedb-core --test schema_ddl_mysql -- --ignored

mod common;

use std::sync::Arc;
use std::time::Duration;

use common::{change, connect, object, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::catalog::{ObjectGroup, ObjectKind, TableRef};
use lithedb_core::db::driver::DatabaseDriver;
use lithedb_core::db::session::{run_changes, QueryError, QuerySession};
use serde_json::json;
use tokio::sync::watch;

fn config() -> ConnectionConfig {
    server_config(DriverType::MySQL, "TEST_MYSQL", 3306)
}

/// Every test gets a database of its own.
async fn setup(name: &str, sql: &[&str]) -> (Arc<dyn DatabaseDriver>, Box<dyn QuerySession>) {
    let admin = connect(&config()).await;
    let _ = admin.drop_database(name).await;
    admin.create_database(name).await.expect("create database");
    let driver = connect(&ConnectionConfig {
        database: name.to_string(),
        ..config()
    })
    .await;
    let mut session = driver.open_session("").await.expect("session");
    for sql in sql {
        run(session.as_mut(), sql).await.expect(sql);
    }
    (driver, session)
}

#[tokio::test]
#[ignore]
async fn mysql_lists_objects_and_reads_their_ddl_test() {
    let name = "lithe_objects";
    let (driver, _session) = setup(
        name,
        &[
            "CREATE TABLE `we``ird` (id INT PRIMARY KEY, KEY k (id))",
            "CREATE VIEW v AS SELECT id FROM `we``ird`",
            "CREATE FUNCTION f(a INT) RETURNS INT DETERMINISTIC RETURN a",
            "CREATE PROCEDURE p() BEGIN SELECT 1; SELECT 2; END",
            "CREATE TRIGGER tr BEFORE INSERT ON `we``ird` FOR EACH ROW SET NEW.id = NEW.id + 1",
        ],
    )
    .await;
    assert!(driver.list_schemas().await.expect("schemas").is_empty());
    let mut found = Vec::new();
    for group in [
        ObjectGroup::Tables,
        ObjectGroup::Views,
        ObjectGroup::Routines,
        ObjectGroup::Triggers,
        ObjectGroup::Sequences,
    ] {
        for object in driver.list_objects(name, "", group).await.expect("list") {
            let ddl = driver.object_ddl(&object).await.expect("ddl");
            assert!(ddl.contains("CREATE "), "{ddl}");
            found.push((object.name, object.kind, object.detail));
        }
    }
    let expected = [
        ("we`ird", ObjectKind::Table, ""),
        ("v", ObjectKind::View, ""),
        ("f", ObjectKind::Function, ""),
        ("p", ObjectKind::Procedure, ""),
        ("tr", ObjectKind::Trigger, "we`ird"),
    ]
    .map(|(name, kind, detail)| (name.to_string(), kind, detail.to_string()));
    assert_eq!(found, expected);

    let procedure = object("", "p", ObjectKind::Procedure, "");
    let ddl = driver.object_ddl(&procedure).await.expect("ddl");
    let statements = lithedb_core::db::sql_text::split(&DriverType::MySQL, &ddl);
    assert_eq!(statements.len(), 1, "{ddl}");
}

#[tokio::test]
#[ignore]
async fn mysql_column_edit_keeps_everything_else_test() {
    let name = "lithe_edit";
    let (driver, mut session) = setup(
        name,
        &["CREATE TABLE t (
                id INT PRIMARY KEY AUTO_INCREMENT,
                label VARCHAR(20) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL
                    DEFAULT 'a, b' COMMENT 'it''s a \"label\"',
                changed TIMESTAMP NULL DEFAULT NULL ON UPDATE CURRENT_TIMESTAMP,
                kind ENUM('x y', 'z') DEFAULT 'z',
                n INT,
                total INT GENERATED ALWAYS AS (n * 2) VIRTUAL
            )"],
    )
    .await;
    let d = driver.as_ref();
    let table = json!({"name": "t"});
    let reference = TableRef::from("t");
    let before = driver
        .list_columns(name, &reference)
        .await
        .expect("columns");
    let defaults: Vec<_> = before.iter().map(|c| c.default_value.as_deref()).collect();
    assert_eq!(
        defaults,
        [None, Some("'a, b'"), None, Some("'z'"), None, None]
    );

    let statements = change(
        d,
        false,
        json!({"action": "alter_column", "table": table,
        "column": "label", "new_name": "title", "data_type": "varchar(40)"}),
    )
    .await;
    assert_eq!(statements.len(), 1);
    change(
        d,
        false,
        json!({"action": "alter_column", "table": table, "column": "changed",
        "set_default": "CURRENT_TIMESTAMP", "nullable": false}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "alter_column", "table": table, "column": "id",
        "data_type": "bigint"}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "alter_column", "table": table, "column": "total",
        "data_type": "bigint"}),
    )
    .await;
    let ddl = scalar_at(session.as_mut(), "SHOW CREATE TABLE t", 1).await;
    for line in [
        "`id` bigint NOT NULL AUTO_INCREMENT,",
        "`title` varchar(40) CHARACTER SET latin1 COLLATE latin1_bin NOT NULL DEFAULT 'a, b' \
         COMMENT 'it''s a \"label\"',",
        "`changed` timestamp NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,",
        "`total` bigint GENERATED ALWAYS AS ((`n` * 2)) VIRTUAL,",
    ] {
        assert!(ddl.contains(line), "{line} is missing in\n{ddl}");
    }
}

async fn scalar_at(session: &mut dyn QuerySession, sql: &str, column: usize) -> String {
    run(session, sql).await.expect(sql).rows[0][column]
        .clone()
        .expect("value")
}

#[tokio::test]
#[ignore]
async fn mysql_changes_test() {
    let name = "lithe_changes";
    let (driver, mut session) = setup(name, &[]).await;
    let d = driver.as_ref();
    let table = json!({"name": "items"});
    let id = json!({"name": "id", "data_type": "bigint", "nullable": false,
                    "primary_key": true, "auto_increment": true});
    change(
        d,
        false,
        json!({"action": "create_table", "table": {"name": "parent"}, "columns": [id]}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "create_table", "table": table, "columns": [id,
        {"name": "code", "data_type": "varchar(9)", "default_value": "'x'"}]}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "add_column", "table": table,
        "column": {"name": "parent_id", "data_type": "bigint"}}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "create_index", "table": table, "name": "by code",
        "columns": ["code", "id"]}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "add_foreign_key", "table": table, "name": "fk",
        "columns": ["parent_id"], "referenced_table": {"name": "parent"},
        "referenced_columns": ["id"], "on_delete": "CASCADE"}),
    )
    .await;
    let keys = driver
        .list_foreign_keys(name, &TableRef::from("items"))
        .await
        .expect("keys");
    assert_eq!(
        (&*keys[0].referenced_schema, &*keys[0].referenced_table),
        ("", "parent")
    );

    change(
        d,
        false,
        json!({"action": "drop_foreign_key", "table": table, "name": "fk"}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "drop_index", "table": table, "name": "by code"}),
    )
    .await;
    change(
        d,
        false,
        json!({"action": "drop_column", "table": table, "column": "parent_id"}),
    )
    .await;
    let s = session.as_mut();
    run(s, "INSERT INTO items (code) VALUES ('a')")
        .await
        .expect("insert");
    change(
        d,
        false,
        json!({"action": "truncate_table", "table": table}),
    )
    .await;
    assert_eq!(scalar(s, "SELECT count(*) FROM items").await, "0");
    change(
        d,
        false,
        json!({"action": "rename_table", "table": table, "new_name": "things"}),
    )
    .await;

    // A transaction that read the table blocks the drop until it is stopped.
    s.set_autocommit(false).await.expect("manual");
    run(s, "SELECT * FROM things").await.expect("lock");
    let mut other = driver.open_session("").await.expect("session");
    let (sender, signal) = watch::channel(false);
    let drop = ["DROP TABLE `things`".to_string()];
    let cancel = async {
        tokio::time::sleep(Duration::from_millis(300)).await;
        sender.send(true).expect("still waiting");
    };
    let (result, ()) = tokio::join!(run_changes(other.as_mut(), &drop, false, signal), cancel);
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    run(s, "COMMIT").await.expect("commit");
    change(
        d,
        false,
        json!({"action": "drop_table", "table": {"name": "things"}}),
    )
    .await;
}
