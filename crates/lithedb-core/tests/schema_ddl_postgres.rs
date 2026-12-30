//! Requires a live server:
//! TEST_PG_HOST=localhost TEST_PG_PORT=5432 TEST_PG_USER=user TEST_PG_PASS=pass TEST_PG_DB=db \
//!   cargo test -p lithedb-core --test schema_ddl_postgres -- --ignored

mod common;

use std::time::Duration;

use common::{apply, change, connect, object, plan, run, scalar, server_config};
use lithedb_core::config::connection::DriverType;
use lithedb_core::db::catalog::{ObjectGroup, ObjectKind, TableRef};
use lithedb_core::db::driver::{CellValue, DatabaseDriver};
use lithedb_core::db::rows::{RowChange, TableQuery};
use lithedb_core::db::session::{run_changes, QueryError, QuerySession};
use serde_json::json;
use tokio::sync::watch;

async fn setup(schema: &str, sql: &[&str]) -> (std::sync::Arc<dyn DatabaseDriver>, Session) {
    let driver = connect(&server_config(DriverType::PostgreSQL, "TEST_PG", 5432)).await;
    let mut session = driver.open_session("").await.expect("session");
    let s = session.as_mut();
    run(s, &format!("DROP SCHEMA IF EXISTS \"{schema}\" CASCADE"))
        .await
        .expect("drop schema");
    run(s, &format!("CREATE SCHEMA \"{schema}\""))
        .await
        .expect("create schema");
    for sql in sql {
        run(s, sql).await.expect(sql);
    }
    (driver, session)
}

type Session = Box<dyn QuerySession>;

#[tokio::test]
#[ignore]
async fn postgres_same_table_name_in_two_schemas_test() {
    let schema = "Lithe.A";
    let (driver, mut session) = setup(
        schema,
        &[
            "DROP TABLE IF EXISTS public.same_name",
            "CREATE TABLE public.same_name (id int PRIMARY KEY, only_public text)",
            "INSERT INTO public.same_name VALUES (1, 'public')",
            "CREATE TABLE \"Lithe.A\".same_name (id int PRIMARY KEY, only_a text DEFAULT 'x')",
            "CREATE INDEX a_idx ON \"Lithe.A\".same_name (only_a)",
            "CREATE TABLE \"Lithe.A\".child (id int REFERENCES public.same_name)",
        ],
    )
    .await;
    let table = TableRef::new(schema, "same_name");
    let cell = |column: &str, data_type: &str, value: &str| CellValue {
        column: column.to_string(),
        data_type: data_type.to_string(),
        value: Some(value.to_string()),
    };
    let id = [cell("id", "integer", "1")];
    let row = [cell("id", "integer", "1"), cell("only_a", "text", "a")];
    assert_eq!(
        driver
            .save_rows(
                &table,
                &[RowChange::Insert {
                    values: row.to_vec()
                }]
            )
            .await,
        Ok(1)
    );
    let edit = [cell("only_a", "text", "b")];
    assert_eq!(
        driver
            .save_rows(
                &table,
                &[RowChange::Update {
                    values: edit.to_vec(),
                    keys: id.to_vec()
                }]
            )
            .await,
        Ok(1)
    );

    let data = driver
        .fetch_table_data(&table, &TableQuery::sorted_by("id"), 0, 10)
        .await
        .expect("data");
    assert_eq!(data.columns, ["id", "only_a"]);
    assert_eq!(data.rows[0][1].as_deref(), Some("b"));
    assert_eq!(
        driver
            .save_rows(&table, &[RowChange::Delete { keys: id.to_vec() }])
            .await,
        Ok(1)
    );
    let public = scalar(session.as_mut(), "SELECT count(*) FROM public.same_name").await;
    assert_eq!(public, "1");

    let columns = driver.list_columns("", &table).await.expect("columns");
    assert_eq!(columns[1].default_value.as_deref(), Some("'x'::text"));
    assert!(columns[0].is_primary_key && !columns[1].is_primary_key);
    let indexes = driver.list_indexes("", &table).await.expect("indexes");
    let found: Vec<_> = indexes
        .iter()
        .map(|i| (i.name.as_str(), i.constraint))
        .collect();
    assert_eq!(found, [("a_idx", false), ("same_name_pkey", true)]);
    let keys = driver
        .list_foreign_keys("", &TableRef::new(schema, "child"))
        .await
        .expect("keys");
    assert_eq!(keys[0].referenced_schema, "public");

    let completions = driver.list_all_columns("").await.expect("completions");
    let visible = |schema: &str| {
        completions
            .iter()
            .find(|c| c.schema == schema && c.table == "same_name")
            .map(|c| c.visible)
    };
    assert_eq!(
        (visible("public"), visible(schema)),
        (Some(true), Some(false))
    );
}

#[tokio::test]
#[ignore]
async fn postgres_lists_every_kind_of_object_test() {
    let schema = "lithe_objects";
    let (driver, _session) = setup(
        schema,
        &[
            "CREATE TABLE lithe_objects.t (id serial PRIMARY KEY)",
            "CREATE VIEW lithe_objects.v AS SELECT id FROM lithe_objects.t",
            "CREATE MATERIALIZED VIEW lithe_objects.m AS SELECT 1 AS one",
            "CREATE FUNCTION lithe_objects.f(a int) RETURNS int LANGUAGE sql AS 'SELECT a'",
            "CREATE FUNCTION lithe_objects.f(a text) RETURNS text LANGUAGE sql AS 'SELECT a'",
            "CREATE AGGREGATE lithe_objects.total(int) (sfunc = int4pl, stype = int)",
            "CREATE PROCEDURE lithe_objects.p() LANGUAGE sql AS 'SELECT 1'",
            "CREATE FUNCTION lithe_objects.tf() RETURNS trigger LANGUAGE plpgsql \
             AS 'BEGIN RETURN NEW; END'",
            "CREATE TRIGGER tr BEFORE INSERT ON lithe_objects.t \
             FOR EACH ROW EXECUTE FUNCTION lithe_objects.tf()",
        ],
    )
    .await;
    let schemas = driver.list_schemas().await.expect("schemas");
    assert!(schemas.iter().any(|s| s.name == schema && !s.system));
    assert!(schemas.last().is_some_and(|s| s.system));

    let mut found = Vec::new();
    for group in [
        ObjectGroup::Tables,
        ObjectGroup::Views,
        ObjectGroup::Routines,
        ObjectGroup::Triggers,
        ObjectGroup::Sequences,
    ] {
        let objects = driver.list_objects("", schema, group).await.expect("list");
        for object in objects {
            let ddl = driver.object_ddl(&object).await.expect("ddl");
            assert!(ddl.starts_with("CREATE "), "{ddl}");
            found.push((object.name, object.kind, object.detail));
        }
    }
    let expected = [
        ("t", ObjectKind::Table, ""),
        ("m", ObjectKind::MaterializedView, ""),
        ("v", ObjectKind::View, ""),
        ("f", ObjectKind::Function, "a integer"),
        ("f", ObjectKind::Function, "a text"),
        ("p", ObjectKind::Procedure, ""),
        ("tf", ObjectKind::Function, ""),
        ("tr", ObjectKind::Trigger, "t"),
        ("t_id_seq", ObjectKind::Sequence, ""),
    ]
    .map(|(name, kind, detail)| (name.to_string(), kind, detail.to_string()));
    assert_eq!(found, expected);
    let text = object(schema, "f", ObjectKind::Function, "a text");
    let ddl = driver.object_ddl(&text).await.expect("ddl");
    assert!(ddl.contains("RETURNS text"), "{ddl}");
}

#[tokio::test]
#[ignore]
async fn postgres_table_ddl_recreates_the_table_test() {
    let schema = "lithe_ddl";
    let (driver, mut session) = setup(
        schema,
        &[
            "CREATE TABLE lithe_ddl.parent (id bigint PRIMARY KEY)",
            "CREATE TABLE lithe_ddl.full_table (
                id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
                \"Name\" varchar(20) COLLATE \"C\" NOT NULL DEFAULT 'it''s',
                price numeric(10,2) CHECK (price > 0),
                doubled numeric GENERATED ALWAYS AS (price * 2) STORED,
                parent_id bigint REFERENCES lithe_ddl.parent ON DELETE CASCADE,
                UNIQUE (\"Name\", price)
            ) WITH (fillfactor=70)",
            "CREATE INDEX partial_idx ON lithe_ddl.full_table (lower(\"Name\")) WHERE price > 5",
            "COMMENT ON TABLE lithe_ddl.full_table IS 'a ''quoted'' comment'",
            "COMMENT ON COLUMN lithe_ddl.full_table.price IS 'cents'",
            "CREATE TABLE lithe_ddl.parted (id int, at date) PARTITION BY RANGE (at)",
            "CREATE TABLE lithe_ddl.part_2026 PARTITION OF lithe_ddl.parted \
             FOR VALUES FROM ('2026-01-01') TO ('2027-01-01')",
            "CREATE UNLOGGED TABLE lithe_ddl.no_columns ()",
        ],
    )
    .await;
    for name in ["full_table", "part_2026", "parted", "no_columns"] {
        let table = object(schema, name, ObjectKind::Table, "");
        let ddl = driver.object_ddl(&table).await.expect("ddl");
        run(session.as_mut(), &format!("DROP TABLE lithe_ddl.{name}"))
            .await
            .expect("drop");
        for statement in lithedb_core::db::sql_text::split(&DriverType::PostgreSQL, &ddl) {
            run(session.as_mut(), &statement.text)
                .await
                .unwrap_or_else(|e| panic!("{e:?}\n{ddl}"));
        }
        assert_eq!(driver.object_ddl(&table).await.expect("ddl"), ddl);
        if name == "full_table" {
            for part in [
                "fillfactor=70",
                "COLLATE",
                "STORED",
                "ON DELETE CASCADE",
                "WHERE",
            ] {
                assert!(ddl.contains(part), "{part} is missing in\n{ddl}");
            }
        }
    }
}

#[tokio::test]
#[ignore]
async fn postgres_changes_apply_to_the_right_schema_test() {
    let schema = "Lithe Edit";
    let (driver, mut session) = setup(schema, &[]).await;
    let d = driver.as_ref();
    let table = json!({"schema": schema, "name": "items"});
    let parent = json!({"schema": schema, "name": "parent"});
    let id = json!({"name": "id", "data_type": "bigint", "nullable": false,
                    "primary_key": true, "auto_increment": true});
    change(
        d,
        true,
        json!({"action": "create_table", "table": parent, "columns": [id]}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "create_table", "table": table, "columns": [id,
        {"name": "code", "data_type": "text", "default_value": "'1'"}]}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "add_column", "table": table,
        "column": {"name": "parent_id", "data_type": "bigint"}}),
    )
    .await;
    // The text default cannot become an integer, so it has to be replaced in order.
    change(
        d,
        true,
        json!({"action": "alter_column", "table": table, "column": "code",
        "new_name": "Code", "data_type": "varchar(5)", "nullable": false, "set_default": "'ab'"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "create_index", "table": table, "name": "code idx",
        "columns": ["Code", "id"], "unique": true}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "add_foreign_key", "table": table, "name": "to parent",
        "columns": ["parent_id"], "referenced_table": parent, "referenced_columns": ["id"],
        "on_delete": "SET NULL"}),
    )
    .await;

    let reference = TableRef::new(schema, "items");
    let columns = driver.list_columns("", &reference).await.expect("columns");
    let code = columns.iter().find(|c| c.name == "Code").expect("renamed");
    assert_eq!(code.data_type, "character varying(5)");
    assert!(!code.nullable);
    let keys = driver
        .list_foreign_keys("", &reference)
        .await
        .expect("keys");
    assert_eq!(keys[0].name, "to parent");

    change(
        d,
        true,
        json!({"action": "drop_foreign_key", "table": table, "name": "to parent"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "drop_index", "table": table, "name": "code idx"}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "drop_index", "table": table, "name": "items_pkey",
        "constraint": true}),
    )
    .await;
    change(
        d,
        true,
        json!({"action": "drop_column", "table": table, "column": "parent_id"}),
    )
    .await;
    let s = session.as_mut();
    run(
        s,
        "INSERT INTO \"Lithe Edit\".items (\"Code\") VALUES ('x')",
    )
    .await
    .expect("insert");
    change(d, true, json!({"action": "truncate_table", "table": table})).await;
    assert_eq!(
        scalar(s, "SELECT count(*) FROM \"Lithe Edit\".items").await,
        "0"
    );
    change(
        d,
        true,
        json!({"action": "rename_table", "table": table, "new_name": "things"}),
    )
    .await;
    let things = json!({"schema": schema, "name": "things"});
    run(
        s,
        "CREATE VIEW \"Lithe Edit\".v AS SELECT * FROM \"Lithe Edit\".things",
    )
    .await
    .expect("view");
    let drop = plan(d, json!({"action": "drop_table", "table": things})).await;
    assert!(apply(d, &drop.expect("plan"), true).await.is_err());
    change(
        d,
        true,
        json!({"action": "drop_table", "table": things, "cascade": true}),
    )
    .await;
    let left = driver
        .list_objects("", schema, ObjectGroup::Tables)
        .await
        .expect("tables");
    assert_eq!(left.len(), 1);
}

#[tokio::test]
#[ignore]
async fn postgres_failed_or_cancelled_change_leaves_nothing_behind_test() {
    let schema = "lithe_atomic";
    let (driver, mut session) = setup(
        schema,
        &[
            "CREATE TABLE lithe_atomic.t (a text)",
            "INSERT INTO lithe_atomic.t VALUES (NULL)",
        ],
    )
    .await;
    let edit = json!({"action": "alter_column", "table": {"schema": schema, "name": "t"},
        "column": "a", "data_type": "varchar(9)", "nullable": false});
    let statements = plan(driver.as_ref(), edit).await.expect("plan");
    assert_eq!(statements.len(), 2);
    let error = apply(driver.as_ref(), &statements, true).await;
    assert!(matches!(error, Err(QueryError::Failed(_))), "{error:?}");
    let table = TableRef::new(schema, "t");
    let columns = driver.list_columns("", &table).await.expect("columns");
    assert_eq!(columns[0].data_type, "text");

    // An open transaction in a SQL tab holds the lock, so the change waits until it is stopped.
    let s = session.as_mut();
    s.set_autocommit(false).await.expect("manual");
    run(s, "SELECT * FROM lithe_atomic.t").await.expect("lock");
    let mut other = driver.open_session("").await.expect("session");
    let (sender, signal) = watch::channel(false);
    let drop = ["DROP TABLE lithe_atomic.t".to_string()];
    let cancel = async {
        tokio::time::sleep(Duration::from_millis(300)).await;
        sender.send(true).expect("still waiting");
    };
    let (result, ()) = tokio::time::timeout(Duration::from_secs(5), async {
        tokio::join!(run_changes(other.as_mut(), &drop, true, signal), cancel)
    })
    .await
    .expect("cancelled in time");
    assert!(
        matches!(result, Err(QueryError::Cancelled(_))),
        "{result:?}"
    );
    run(s, "COMMIT").await.expect("commit");
    assert_eq!(scalar(s, "SELECT count(*) FROM lithe_atomic.t").await, "1");
}
