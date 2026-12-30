//! Reading, saving, exporting and importing table rows. The PostgreSQL and MySQL tests need
//! live servers; see `query_session_postgres.rs` and `query_session_mysql.rs`.

mod common;

use std::fs;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Duration;

use common::{connect, run, scalar, server_config};
use lithedb_core::config::connection::{ConnectionConfig, DriverType};
use lithedb_core::db::catalog::TableRef;
use lithedb_core::db::driver::DatabaseDriver;
use lithedb_core::db::rows::{save_rows, RowChange, SaveError, Select, TableQuery};
use lithedb_core::db::session::QueryError;
use lithedb_core::db::sql_text;
use lithedb_core::db::transfer::{export_table, import_csv, preview_csv};
use serde_json::{json, Value};
use tokio::sync::watch;

struct Fixture {
    driver: Arc<dyn DatabaseDriver>,
    dir: PathBuf,
    table: TableRef,
}

impl Drop for Fixture {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.dir);
    }
}

/// Every test works on a table of its own, called `name`.
async fn fixture(engine: DriverType, name: &str, sql: &[&str]) -> Fixture {
    let dir =
        std::env::temp_dir().join(format!("lithedb-{name}-{engine:?}-{}", std::process::id()));
    fs::create_dir_all(&dir).expect("dir");
    let config = match engine {
        DriverType::PostgreSQL => server_config(engine, "TEST_PG", 5432),
        DriverType::MySQL => server_config(engine, "TEST_MYSQL", 3306),
        DriverType::SQLite => {
            let database = dir.join("app.db");
            fs::File::create(&database).expect("database");
            ConnectionConfig {
                id: name.to_string(),
                name: name.to_string(),
                driver: engine,
                host: String::new(),
                port: 0,
                username: String::new(),
                password: String::new(),
                database: database.to_string_lossy().into_owned(),
                ssl: false,
                options: Default::default(),
            }
        }
    };
    let driver = connect(&config).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, &format!("DROP TABLE IF EXISTS {name}"))
        .await
        .expect("drop");
    for sql in sql {
        run(s, sql).await.expect(sql);
    }
    Fixture {
        driver,
        dir,
        table: name.into(),
    }
}

impl Fixture {
    async fn rows(&self, query: Value) -> Vec<Vec<Option<String>>> {
        self.driver
            .fetch_table_data(&self.table, &parse(query), 0, 100)
            .await
            .expect("rows")
            .rows
    }

    async fn first(&self, query: Value) -> Vec<String> {
        let rows = self.rows(query).await;
        rows.into_iter()
            .map(|row| row[0].clone().unwrap_or_default())
            .collect()
    }

    async fn save(&mut self, changes: Value) -> Result<u64, SaveError> {
        let changes: Vec<RowChange> = serde_json::from_value(changes).expect("changes");
        let (_sender, signal) = watch::channel(false);
        let driver = self.driver.driver_type();
        let mut session = self.driver.open_session("").await.expect("session");
        save_rows(session.as_mut(), &driver, &self.table, &changes, signal).await
    }

    async fn export(&self, file: &str, query: Value, options: Value) -> Result<u64, QueryError> {
        let mut options = options;
        options["path"] = json!(self.dir.join(file));
        let options = serde_json::from_value(options).expect("options");
        let (_sender, signal) = watch::channel(false);
        let mut session = self.driver.open_session("").await.expect("session");
        export_table(
            self.driver.as_ref(),
            session.as_mut(),
            &self.table,
            &parse(query),
            &options,
            &|_| {},
            signal,
        )
        .await
    }

    async fn import(&self, file: &str, options: Value) -> Result<u64, QueryError> {
        let mut options = options;
        options["path"] = json!(self.dir.join(file));
        let options = serde_json::from_value(options).expect("options");
        let (_sender, signal) = watch::channel(false);
        let mut session = self.driver.open_session("").await.expect("session");
        import_csv(
            session.as_mut(),
            &self.driver.driver_type(),
            &self.table,
            &options,
            &|_| {},
            signal,
        )
        .await
    }

    async fn mapping(&self) -> Value {
        let columns = self
            .driver
            .list_columns("", &self.table)
            .await
            .expect("columns");
        columns
            .iter()
            .enumerate()
            .filter(|(_, c)| !c.generated)
            .map(|(field, c)| json!({"field": field, "column": c.name, "data_type": c.data_type}))
            .collect()
    }
}

fn parse(query: Value) -> TableQuery {
    serde_json::from_value(query).expect("query")
}

fn cell(column: &str, data_type: &str, value: Value) -> Value {
    json!({"column": column, "data_type": data_type, "value": value})
}

async fn filters_and_order(engine: DriverType) {
    let create =
        "CREATE TABLE lithe_filter (id INT PRIMARY KEY, name VARCHAR(20), price DECIMAL(6,2))";
    let insert =
        "INSERT INTO lithe_filter VALUES (1, 'Ann', 2), (2, 'ann_b', 10), (3, NULL, 9.5), \
         (10, 'a%c', 10), (20, 'it''s \"x\"', NULL)";
    let f = fixture(engine, "lithe_filter", &[create, insert]).await;
    let filter = |column: &str, operator: &str, value: &str| json!({"filters": [{"column": column, "operator": operator, "value": value}]});
    assert_eq!(f.first(json!({})).await, ["1", "2", "3", "10", "20"]);
    let sorted = f
        .first(json!({"sort_column": "id", "descending": true}))
        .await;
    assert_eq!(sorted, ["20", "10", "3", "2", "1"]);
    let by_price = f.first(json!({"sort_column": "price", "condition": "price IS NOT NULL"}));
    assert_eq!(by_price.await, ["1", "3", "2", "10"]);
    assert_eq!(f.first(filter("id", "greater", "3")).await, ["10", "20"]);
    assert_eq!(f.first(filter("price", "equals", "10")).await, ["2", "10"]);
    assert_eq!(f.first(filter("name", "contains", "%")).await, ["10"]);
    assert_eq!(f.first(filter("name", "contains", "_")).await, ["2"]);
    assert_eq!(
        f.first(filter("name", "starts_with", "AN")).await,
        ["1", "2"]
    );
    assert_eq!(
        f.first(filter("name", "equals", "it's \"x\"")).await,
        ["20"]
    );
    assert_eq!(f.first(filter("name", "is_null", "")).await, ["3"]);
    assert_eq!(
        f.first(filter("name", "not_equals", "a%c")).await,
        ["1", "2", "3", "20"]
    );
    let count = f
        .driver
        .table_sql(
            &f.table,
            &parse(filter("id", "less_or_equal", "3")),
            Select::Count,
        )
        .await
        .expect("count");
    let mut session = f.driver.open_session("").await.expect("session");
    assert_eq!(scalar(session.as_mut(), &count).await, "3");
}

async fn saves_all_or_nothing(engine: DriverType) {
    let create = "CREATE TABLE lithe_save (id INT PRIMARY KEY, name VARCHAR(20) DEFAULT 'd')";
    let insert = "INSERT INTO lithe_save VALUES (1, 'one'), (2, 'two'), (3, 'three')";
    let mut f = fixture(engine, "lithe_save", &[create, insert]).await;
    let id = |value: &str| json!([cell("id", "int", json!(value))]);
    let name = |value: Value| json!([cell("name", "varchar(20)", value)]);
    let saved = f
        .save(json!([
            {"op": "update", "values": name(json!("")), "keys": id("1")},
            {"op": "update", "values": name(Value::Null), "keys": id("2")},
            {"op": "delete", "keys": id("3")},
            {"op": "insert", "values": id("4")},
            {"op": "update", "values": name(json!("d")), "keys": id("4")},
            {"op": "insert", "values": [cell("id", "int", json!("5")),
                cell("name", "varchar(20)", json!("NULL \\ 'q'"))]},
        ]))
        .await;
    assert_eq!(saved, Ok(6));
    let names: Vec<Option<String>> = f
        .rows(json!({}))
        .await
        .into_iter()
        .map(|r| r[1].clone())
        .collect();
    let expected = [Some(""), None, Some("d"), Some("NULL \\ 'q'")];
    assert_eq!(names, expected.map(|n| n.map(str::to_string)));

    let failure = f
        .save(json!([
            {"op": "delete", "keys": id("1")},
            {"op": "update", "values": name(json!("x")), "keys": id("99")},
        ]))
        .await
        .expect_err("missing row");
    assert_eq!(failure.change, Some(1));
    assert_eq!(f.first(json!({})).await, ["1", "2", "4", "5"]);
}

async fn duplicate_rows_are_never_changed_together(engine: DriverType) {
    let create = "CREATE TABLE lithe_twins (a INT, b VARCHAR(9))";
    let insert = "INSERT INTO lithe_twins VALUES (1, NULL), (1, NULL), (2, 'x')";
    let mut f = fixture(engine, "lithe_twins", &[create, insert]).await;
    let keys = |a: &str, b: Value| json!([cell("a", "int", json!(a)), cell("b", "varchar(9)", b)]);
    let failure = f
        .save(json!([{"op": "delete", "keys": keys("1", Value::Null)}]))
        .await
        .expect_err("two rows match");
    assert!(matches!(&failure.error, QueryError::Failed(m) if m.starts_with("2 rows")));
    assert_eq!(f.rows(json!({})).await.len(), 3);
    let single = f.save(json!([{"op": "delete", "keys": keys("2", json!("x"))}]));
    assert_eq!(single.await, Ok(1));
}

/// Exports to SQL and CSV, and loads both back into the empty table.
async fn round_trip(engine: DriverType, name: &str, setup: &[&str]) {
    let f = fixture(engine.clone(), name, setup).await;
    let before = f.rows(json!({})).await;
    assert!(before.len() > 1);
    let mut session = f.driver.open_session("").await.expect("session");
    let s = session.as_mut();
    let count = before.len() as u64;

    assert_eq!(
        f.export("t.sql", json!({}), json!({"format": "sql"})).await,
        Ok(count)
    );
    run(s, &format!("DELETE FROM {name}")).await.expect("clear");
    let sql = fs::read_to_string(f.dir.join("t.sql")).expect("sql file");
    for statement in sql_text::split(&engine, &sql) {
        run(s, &statement.text)
            .await
            .unwrap_or_else(|e| panic!("{e:?}\n{sql}"));
    }
    assert_eq!(f.rows(json!({})).await, before, "{sql}");

    assert_eq!(
        f.export("t.csv", json!({}), json!({"format": "csv"})).await,
        Ok(count)
    );
    run(s, &format!("DELETE FROM {name}")).await.expect("clear");
    let options = json!({"delimiter": ",", "header": true, "empty_is_null": true,
                         "mapping": f.mapping().await});
    let text = fs::read_to_string(f.dir.join("t.csv")).expect("csv file");
    assert_eq!(f.import("t.csv", options).await, Ok(count), "{text}");
    assert_eq!(f.rows(json!({})).await, before, "{text}");

    f.export("t.json", json!({}), json!({"format": "json"}))
        .await
        .expect("json");
    let text = fs::read_to_string(f.dir.join("t.json")).expect("json file");
    let rows: Vec<Value> = serde_json::from_str(&text).unwrap_or_else(|e| panic!("{e}\n{text}"));
    assert_eq!(rows.len() as u64, count);
    assert_eq!(rows[0]["id"], json!(1));
    let left: Vec<_> = fs::read_dir(&f.dir).expect("dir").flatten().collect();
    assert!(left
        .iter()
        .all(|e| !e.file_name().to_string_lossy().ends_with(".part")));
}

async fn failed_import_names_the_line(engine: DriverType) {
    let create = "CREATE TABLE lithe_import (id INT PRIMARY KEY, name VARCHAR(20) NOT NULL)";
    let f = fixture(engine, "lithe_import", &[create]).await;
    let options = json!({"delimiter": ";", "header": true, "empty_is_null": true,
                         "mapping": f.mapping().await});
    let mut text = String::from("id;name\n");
    for id in 1..=1200 {
        let name = if id == 900 {
            String::new()
        } else {
            format!("n{id}")
        };
        text.push_str(&format!("{id};{name}\n"));
    }
    fs::write(f.dir.join("bad.csv"), &text).expect("file");
    let error = f
        .import("bad.csv", options.clone())
        .await
        .expect_err("null name");
    let message = error.into_message();
    assert!(message.starts_with("Line 901:"), "{message}");
    assert!(f.rows(json!({})).await.is_empty());

    fs::write(f.dir.join("short.csv"), "id;name\n1;a\n2\n").expect("file");
    let error = f
        .import("short.csv", options.clone())
        .await
        .expect_err("short row");
    assert!(error.into_message().starts_with("Line 3:"));

    fs::write(f.dir.join("good.csv"), text.replace("900;\n", "900;\"\"\n")).expect("file");
    assert_eq!(f.import("good.csv", options).await, Ok(1200));
    let preview = preview_csv(&f.dir.join("good.csv"), None).expect("preview");
    assert_eq!(preview.delimiter, ";");
    assert_eq!(preview.rows[0], ["id", "name"]);
}

const PG_TYPES: &[&str] = &[
    "CREATE TABLE lithe_types_pg (id int PRIMARY KEY, big numeric, f double precision, t text, \
     b bytea, j jsonb, arr text[], at timestamptz, ok boolean, u uuid, r int4range, \
     span interval, twice int GENERATED ALWAYS AS (id * 2) STORED)",
    "INSERT INTO lithe_types_pg VALUES (1, 12345678901234567890.123, 0.1, E'a\\\\b''c\\n\"d\",e', \
     '\\x00ff', '{\"a\": [1, null]}', ARRAY['x,y', NULL, 'q\"'], '2024-02-29 10:00:00+07', true, \
     '123e4567-e89b-12d3-a456-426614174000', '[1,5)', '1 day 02:00:00')",
    "INSERT INTO lithe_types_pg (id, t, big, f) VALUES (2, '', 'NaN', '-Infinity')",
    "INSERT INTO lithe_types_pg (id, t) VALUES (3, 'NULL'), (4, NULL), (5, 'việt')",
];
const MYSQL_TYPES: &[&str] = &[
    "CREATE TABLE lithe_types_my (id INT PRIMARY KEY, big DECIMAL(30,3), f DOUBLE, t TEXT, \
     b VARBINARY(20), bits BIT(10), j JSON, at DATETIME(3), ok TINYINT(1), e ENUM('x','y z'), \
     twice INT GENERATED ALWAYS AS (id * 2) VIRTUAL)",
    "INSERT INTO lithe_types_my (id, big, f, t, b, bits, j, at, ok, e) VALUES \
     (1, 123456789012345678.123, 0.1, 'a\\\\b''c\\n\"d\",e', 0x00FF, b'1000000001', \
     '{\"a\": [1, null]}', '2024-02-29 10:00:00.123', 1, 'y z')",
    "INSERT INTO lithe_types_my (id, t, b) VALUES (2, '', ''), (3, 'NULL', NULL), (4, NULL, NULL), \
     (5, 'việt', 0x5C)",
];
const SQLITE_TYPES: &[&str] = &[
    "CREATE TABLE lithe_types_lite (id INTEGER PRIMARY KEY, f REAL, t TEXT, b BLOB, ok BOOLEAN, \
     twice INT GENERATED ALWAYS AS (id * 2))",
    "INSERT INTO lithe_types_lite VALUES (1, 0.1, 'a\\b''c' || char(10) || '\"d\",e', x'00ff', 1)",
    "INSERT INTO lithe_types_lite (id, t) VALUES (2, ''), (3, 'NULL'), (4, NULL), (5, 'việt')",
];

#[tokio::test]
async fn sqlite_table_data_test() {
    filters_and_order(DriverType::SQLite).await;
    saves_all_or_nothing(DriverType::SQLite).await;
    duplicate_rows_are_never_changed_together(DriverType::SQLite).await;
    failed_import_names_the_line(DriverType::SQLite).await;
    round_trip(DriverType::SQLite, "lithe_types_lite", SQLITE_TYPES).await;
}

#[tokio::test]
#[ignore]
async fn postgres_table_data_test() {
    filters_and_order(DriverType::PostgreSQL).await;
    saves_all_or_nothing(DriverType::PostgreSQL).await;
    duplicate_rows_are_never_changed_together(DriverType::PostgreSQL).await;
    failed_import_names_the_line(DriverType::PostgreSQL).await;
    round_trip(DriverType::PostgreSQL, "lithe_types_pg", PG_TYPES).await;
}

#[tokio::test]
#[ignore]
async fn mysql_table_data_test() {
    filters_and_order(DriverType::MySQL).await;
    saves_all_or_nothing(DriverType::MySQL).await;
    duplicate_rows_are_never_changed_together(DriverType::MySQL).await;
    failed_import_names_the_line(DriverType::MySQL).await;
    round_trip(DriverType::MySQL, "lithe_types_my", MYSQL_TYPES).await;
}

#[tokio::test]
#[ignore]
async fn mysql_binary_key_and_float_row_can_be_saved_test() {
    let create = "CREATE TABLE lithe_bin (id BINARY(4) PRIMARY KEY, n INT)";
    let insert = "INSERT INTO lithe_bin VALUES (0x0A0B0C0D, 1)";
    let mut f = fixture(DriverType::MySQL, "lithe_bin", &[create, insert]).await;
    let shown = f.first(json!({})).await;
    let changes = json!([{"op": "update", "values": [cell("n", "int", json!("2"))],
        "keys": [cell("id", "binary(4)", json!(shown[0]))]}]);
    assert_eq!(f.save(changes).await, Ok(1));

    let create = "CREATE TABLE lithe_float (f FLOAT, j JSON)";
    let insert = "INSERT INTO lithe_float VALUES (1.1, '{\"b\": 1}')";
    let mut f = fixture(DriverType::MySQL, "lithe_float", &[create, insert]).await;
    let row = f.rows(json!({})).await.remove(0);
    let changes = json!([{"op": "delete", "keys": [cell("f", "float", json!(row[0])),
        cell("j", "json", json!(row[1]))]}]);
    assert_eq!(f.save(changes).await, Ok(1));
}

#[tokio::test]
#[ignore]
async fn postgres_large_export_streams_and_can_be_stopped_test() {
    let create = "CREATE TABLE lithe_large AS SELECT g AS id, repeat('x', 100) AS t \
         FROM generate_series(1, 300000) g";
    let f = fixture(DriverType::PostgreSQL, "lithe_large", &[create]).await;
    let all = f.export(
        "all.csv",
        json!({}),
        json!({"format": "csv", "header": false}),
    );
    assert_eq!(all.await, Ok(300_000));

    let options = json!({"format": "csv", "path": f.dir.join("stopped.csv")});
    let options = serde_json::from_value(options).expect("options");
    let (sender, signal) = watch::channel(false);
    let seen = AtomicU64::new(0);
    let progress = |rows: u64| {
        seen.store(rows, Ordering::SeqCst);
        let _ = sender.send(true);
    };
    let query = parse(json!({"condition": "pg_sleep(0.0001) IS NOT NULL"}));
    let mut session = f.driver.open_session("").await.expect("session");
    let export = export_table(
        f.driver.as_ref(),
        session.as_mut(),
        &f.table,
        &query,
        &options,
        &progress,
        signal,
    );
    let result = tokio::time::timeout(Duration::from_secs(10), export)
        .await
        .expect("stopped in time");
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    assert!(seen.load(Ordering::SeqCst) > 0);
    assert!(!f.dir.join("stopped.csv").exists());
}
