mod common;

use common::{apply, change, connect, object, plan, run, scalar};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::catalog::{ObjectGroup, ObjectKind, TableRef};
use serde_json::json;

struct TempDb(std::path::PathBuf);

impl TempDb {
    fn new(name: &str) -> Self {
        let file = format!("lithedb-ddl-{name}-{}.db", std::process::id());
        let path = std::env::temp_dir().join(file);
        std::fs::File::create(&path).expect("sqlite file");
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
async fn sqlite_objects_and_changes_test() {
    let db = TempDb::new("changes");
    let driver = connect(&db.config()).await;
    let d = driver.as_ref();
    let table = json!({"name": "my table"});
    change(
        d,
        true,
        json!({"action": "create_table", "table": table, "columns": [
        {"name": "id", "data_type": "INTEGER", "primary_key": true, "auto_increment": true},
        {"name": "code", "data_type": "TEXT", "default_value": "'a'"}]}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "add_column", "table": table,
        "column": {"name": "extra", "data_type": "INT"}}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "create_index", "table": table, "name": "by code",
        "columns": ["code"], "unique": true}),
    )
    .await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, "CREATE VIEW v AS SELECT 1").await.expect("view");
    run(
        s,
        "CREATE TRIGGER tr AFTER INSERT ON \"my table\" BEGIN SELECT 1; END",
    )
    .await
    .expect("trigger");
    let mut names = Vec::new();
    for group in [
        ObjectGroup::Tables,
        ObjectGroup::Views,
        ObjectGroup::Triggers,
    ] {
        for object in driver.list_objects("main", "", group).await.expect("list") {
            assert!(driver
                .object_ddl(&object)
                .await
                .expect("ddl")
                .starts_with("CREATE"));
            names.push((object.name, object.detail));
        }
    }
    let expected = [("my table", ""), ("v", ""), ("tr", "my table")];
    assert_eq!(names, expected.map(|(a, b)| (a.to_string(), b.to_string())));
    let ddl = driver
        .object_ddl(&object("", "my table", ObjectKind::Table, ""))
        .await
        .expect("ddl");
    assert!(ddl.contains("CREATE UNIQUE INDEX \"by code\""), "{ddl}");
    let columns = driver
        .list_columns("main", &TableRef::from("my table"))
        .await
        .expect("columns");
    assert_eq!(columns[1].default_value.as_deref(), Some("'a'"));

    run(s, "INSERT INTO \"my table\" (code) VALUES ('x')")
        .await
        .expect("insert");
    change(
        d,
        true,
        json!({"action": "alter_column", "table": table, "column": "code",
        "new_name": "label"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "drop_index", "table": table, "name": "by code"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "drop_column", "table": table, "column": "extra"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "rename_table", "table": table, "new_name": "t"}),
    )
    .await;
    assert_eq!(scalar(s, "SELECT label FROM t").await, "x");
    change(
        d,
        true,
        json!({"action": "truncate_table", "table": {"name": "t"}}),
    )
    .await;
    assert_eq!(scalar(s, "SELECT count(*) FROM t").await, "0");
    let alter = json!({"action": "alter_column", "table": {"name": "t"}, "column": "label",
        "nullable": false});
    assert!(plan(d, alter).await.is_err());
    change(
        d,
        true,
        json!({"action": "drop_table", "table": {"name": "t"}}),
    )
    .await;
}

#[tokio::test]
async fn sqlite_failed_change_is_rolled_back_test() {
    let db = TempDb::new("atomic");
    let driver = connect(&db.config()).await;
    let statements = ["CREATE TABLE a (id INT)", "CREATE TABLE a (id INT)"].map(str::to_string);
    assert!(apply(driver.as_ref(), &statements, true).await.is_err());
    let tables = driver
        .list_objects("main", "", ObjectGroup::Tables)
        .await
        .expect("tables");
    assert!(tables.is_empty());
}
