#![cfg(target_os = "linux")]

use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

const ENDLESS: &str =
    "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n) SELECT count(*) FROM n";

struct Bridge {
    child: Child,
    stdin: ChildStdin,
    responses: Receiver<Value>,
    dir: PathBuf,
}

impl Bridge {
    fn start(name: &str) -> Self {
        let dir =
            std::env::temp_dir().join(format!("lithedb-daemon-{name}-{}", std::process::id()));
        let config = dir.join("lithedb");
        fs::create_dir_all(&config).expect("config dir");
        let database = dir.join("app.db");
        fs::File::create(&database).expect("sqlite file");
        let connection = |id: &str, path: &str| {
            json!({"id": id, "name": id, "driver": "SQLite", "host": "", "port": 0,
                   "username": "", "database": path, "ssl": false})
        };
        let connections = json!({"connections": [
            connection("a", &database.to_string_lossy()),
            connection("missing", "/nonexistent/lithedb.db"),
        ]});
        fs::write(config.join("connections.json"), connections.to_string()).expect("config");

        let mut child = Command::new(env!("CARGO_BIN_EXE_lithedb-bridge"))
            .arg("--daemon")
            .env("XDG_CONFIG_HOME", &dir)
            .env("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .expect("start bridge");
        let stdin = child.stdin.take().expect("stdin");
        let stdout = BufReader::new(child.stdout.take().expect("stdout"));
        let (sender, responses) = channel();
        std::thread::spawn(move || {
            for line in stdout.lines().map_while(Result::ok) {
                let _ = sender.send(serde_json::from_str(&line).expect("json response"));
            }
        });
        Self {
            child,
            stdin,
            responses,
            dir,
        }
    }

    fn send(&mut self, id: &str, command: &str, args: Value) {
        let request = json!({"id": id, "command": command, "args": args});
        writeln!(self.stdin, "{request}").expect("write request");
    }

    /// Returns the next response and checks which request it answers.
    fn expect(&self, id: &str) -> Value {
        let response = self
            .responses
            .recv_timeout(Duration::from_secs(10))
            .unwrap_or_else(|_| panic!("no response for {id}"));
        assert_eq!(response["id"], id, "{response}");
        response
    }

    fn query(&mut self, session: &str, sql: &str) -> Value {
        self.send(sql, "execute-query", json!(["a", "main", sql, session]));
        self.expect(sql)
    }
}

impl Drop for Bridge {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
        let _ = fs::remove_dir_all(&self.dir);
    }
}

#[test]
fn slow_query_blocks_only_its_own_tab_test() {
    let mut bridge = Bridge::start("parallel");
    bridge.query("tab-2", "CREATE TABLE t (id INTEGER PRIMARY KEY)");
    bridge.send(
        "slow",
        "execute-query",
        json!(["a", "main", ENDLESS, "tab-1"]),
    );

    let other = bridge.query("tab-2", "SELECT 1");
    assert_eq!(other["data"]["rows"], json!([["1"]]));
    bridge.send(
        "table",
        "fetch-table",
        json!(["a", "main", {"name": "t"}, 0, 100, {}]),
    );
    assert_eq!(bridge.expect("table")["data"]["columns"], json!(["id"]));
    bridge.send(
        "again",
        "execute-query",
        json!(["a", "main", "SELECT 1", "tab-1"]),
    );
    assert!(bridge.expect("again")["error"]
        .as_str()
        .is_some_and(|e| e.contains("already running")));

    bridge.send("stop", "cancel-query", json!(["tab-1"]));
    assert_eq!(bridge.expect("stop")["data"], true);
    let stopped = bridge.expect("slow");
    assert_eq!(stopped["cancelled"], true, "{stopped}");
    assert_eq!(
        bridge.query("tab-1", "SELECT 2")["data"]["rows"],
        json!([["2"]])
    );
}

#[test]
fn cancel_right_after_execute_is_not_lost_test() {
    let mut bridge = Bridge::start("race");
    for round in 0..10 {
        let id = format!("slow-{round}");
        bridge.send(&id, "execute-query", json!(["a", "main", ENDLESS, "tab"]));
        bridge.send("stop", "cancel-query", json!(["tab"]));
        bridge.expect("stop");
        assert_eq!(bridge.expect(&id)["cancelled"], true);
    }
}

#[test]
fn session_state_lives_until_the_tab_closes_test() {
    let mut bridge = Bridge::start("state");
    bridge.query("tab", "CREATE TEMP TABLE scratch (id INTEGER)");
    let kept = bridge.query("tab", "SELECT id FROM scratch");
    assert_eq!(kept["data"]["columns"], json!(["id"]));
    assert!(bridge.query("other", "SELECT * FROM scratch")["error"].is_string());

    bridge.send("close", "close-session", json!(["tab"]));
    bridge.expect("close");
    assert!(bridge.query("tab", "SELECT 1 FROM scratch")["error"].is_string());
}

#[test]
fn disconnect_and_exit_stop_running_queries_test() {
    let mut bridge = Bridge::start("exit");
    bridge.send(
        "slow",
        "execute-query",
        json!(["a", "main", ENDLESS, "tab"]),
    );
    bridge.send("disconnect", "disconnect-connection", json!(["a"]));
    bridge.expect("disconnect");
    assert_eq!(bridge.expect("slow")["cancelled"], true);

    bridge.send(
        "slow",
        "execute-query",
        json!(["a", "main", ENDLESS, "tab"]),
    );
    bridge.send("bye", "exit", json!([]));
    let start = Instant::now();
    assert!(bridge.child.wait().expect("exit").success());
    assert!(start.elapsed() < Duration::from_secs(4));
}

#[test]
fn connection_errors_are_reported_test() {
    let mut bridge = Bridge::start("errors");
    let args = json!(["missing", "main", "SELECT 1", "tab"]);
    bridge.send("query", "execute-query", args);
    let response = bridge.expect("query");
    assert!(response["error"].is_string(), "{response}");
    assert!(response.get("cancelled").is_none());
}

#[test]
fn manual_commit_reports_and_protects_the_transaction_test() {
    let mut bridge = Bridge::start("manual");
    bridge.query("tab", "CREATE TABLE t (id INTEGER)");
    let args = |sql: &str, database: &str| json!(["a", database, sql, "tab", false]);
    bridge.send(
        "insert",
        "execute-query",
        args("INSERT INTO t VALUES (1)", "main"),
    );
    assert_eq!(bridge.expect("insert")["transaction"], "open");
    let other = bridge.query("other", "SELECT count(*) FROM t");
    assert_eq!(other["data"]["rows"], json!([["0"]]));
    assert_eq!(other["transaction"], "none");

    bridge.send("switch", "execute-query", args("SELECT 1", "elsewhere"));
    assert!(bridge.expect("switch")["error"].is_string());
    bridge.send("commit", "execute-query", args("COMMIT", "main"));
    assert_eq!(bridge.expect("commit")["transaction"], "none");
    let other = bridge.query("other", "SELECT count(*) FROM t");
    assert_eq!(other["data"]["rows"], json!([["1"]]));
}

#[test]
fn editor_commands_test() {
    let mut bridge = Bridge::start("editor");
    bridge.query("tab", "CREATE TABLE t (id INTEGER, name TEXT)");
    bridge.send("complete", "list-completions", json!(["a", "main"]));
    assert_eq!(
        bridge.expect("complete")["data"],
        json!([{"schema": "", "name": "t", "visible": true, "columns": ["id", "name"]}])
    );
    bridge.send(
        "split",
        "split-sql",
        json!(["SQLite", "SELECT 1; SELECT 2", null]),
    );
    assert_eq!(bridge.expect("split")["data"][1]["start"], 10);
    bridge.send(
        "at",
        "split-sql",
        json!(["SQLite", "SELECT 1; SELECT 2", 3]),
    );
    assert_eq!(bridge.expect("at")["data"][0]["text"], "SELECT 1");
    bridge.send("format", "format-sql", json!(["SQLite", "select 1 from t"]));
    assert_eq!(bridge.expect("format")["data"], "select\n  1\nfrom\n  t");

    bridge.send("empty", "load-workspace", json!([]));
    assert!(bridge.expect("empty")["data"].is_null());
    let workspace = json!({"tabs": [{"sql": "SELECT 1"}]});
    bridge.send("save", "save-workspace", json!([workspace]));
    bridge.expect("save");
    bridge.send("load", "load-workspace", json!([]));
    assert_eq!(bridge.expect("load")["data"], workspace);

    bridge.send("history", "list-history", json!(["create", 10]));
    assert_eq!(bridge.expect("history")["data"][0]["status"], "ok");
    bridge.send("clear", "clear-history", json!([]));
    bridge.expect("clear");
    bridge.send("history", "list-history", json!(["", 10]));
    assert_eq!(bridge.expect("history")["data"], json!([]));
}

#[test]
fn schema_changes_are_previewed_then_run_test() {
    let mut bridge = Bridge::start("ddl");
    let change = json!({"action": "create_table", "table": {"schema": "", "name": "t"},
        "columns": [{"name": "id", "data_type": "INTEGER", "primary_key": true}]});
    bridge.send("build", "build-ddl", json!(["a", "main", change]));
    let statements = bridge.expect("build")["data"].clone();
    let list = json!(["a", "main", "", "tables"]);
    bridge.send("before", "list-objects", list.clone());
    assert_eq!(bridge.expect("before")["data"], json!([]));

    bridge.send("run", "run-ddl", json!(["a", "main", statements, "ddl-1"]));
    assert_eq!(bridge.expect("run")["data"], true);
    bridge.send("after", "list-objects", list);
    assert_eq!(
        bridge.expect("after")["data"],
        json!([{"schema": "", "name": "t", "kind": "table", "detail": ""}])
    );
    bridge.send("databases", "list-databases", json!(["a"]));
    assert_eq!(bridge.expect("databases")["data"], json!(["main"]));
    let object = json!({"name": "t", "kind": "table"});
    bridge.send("ddl", "object-ddl", json!(["a", "main", object]));
    assert!(bridge.expect("ddl")["data"]
        .as_str()
        .is_some_and(|ddl| ddl.starts_with("CREATE TABLE \"t\"")));
    bridge.send(
        "fetch",
        "fetch-table",
        json!(["a", "main", {"schema": "", "name": "t"}]),
    );
    assert_eq!(bridge.expect("fetch")["data"]["columns"], json!(["id"]));
    bridge.send("history", "list-history", json!(["CREATE TABLE", 10]));
    assert_eq!(bridge.expect("history")["data"][0]["status"], "ok");
}

#[test]
fn schema_change_can_be_stopped_test() {
    let mut bridge = Bridge::start("ddl-stop");
    bridge.query("tab", "CREATE TABLE t (id INTEGER)");
    let slow = [format!("CREATE TABLE copy AS {ENDLESS}")];
    bridge.send("run", "run-ddl", json!(["a", "main", slow, "ddl-1"]));
    bridge.send("stop", "cancel-query", json!(["ddl-1"]));
    assert_eq!(bridge.expect("stop")["data"], true);
    assert_eq!(bridge.expect("run")["cancelled"], true);
    bridge.send("tables", "list-objects", json!(["a", "main", "", "tables"]));
    assert_eq!(
        bridge.expect("tables")["data"].as_array().map(Vec::len),
        Some(1)
    );
}

#[test]
fn table_rows_are_saved_counted_and_moved_test() {
    let mut bridge = Bridge::start("rows");
    bridge.query("tab", "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT)");
    let table = json!({"schema": "", "name": "t"});
    let cell =
        |column: &str, value: &str| json!({"column": column, "data_type": "", "value": value});
    let insert = |id: &str| json!({"op": "insert", "values": [cell("id", id), cell("name", "x")]});
    let changes = json!([insert("1"), insert("2")]);
    bridge.send(
        "save",
        "save-rows",
        json!(["a", "main", table, "s", changes]),
    );
    assert_eq!(bridge.expect("save")["data"], 2);
    let changes = json!([insert("3"), insert("1")]);
    bridge.send(
        "bad",
        "save-rows",
        json!(["a", "main", table, "s", changes]),
    );
    let bad = bridge.expect("bad");
    assert_eq!(bad["failed_change"], 1, "{bad}");

    let query = json!({"condition": "id > 1"});
    bridge.send(
        "count",
        "count-rows",
        json!(["a", "main", table, "s", query]),
    );
    assert_eq!(bridge.expect("count")["data"], 1);
    let path = bridge.dir.join("t.csv");
    let options = json!({"path": path, "format": "csv"});
    bridge.send(
        "export",
        "export-table",
        json!(["a", "main", table, "s", {}, options]),
    );
    assert_eq!(bridge.expect("export")["data"], 2);
    assert_eq!(
        fs::read_to_string(&path).expect("file"),
        "id,name\n1,x\n2,x\n"
    );
    bridge.send("preview", "preview-csv", json!([path, null]));
    assert_eq!(bridge.expect("preview")["data"]["delimiter"], ",");
    bridge.query("tab", "DELETE FROM t");
    let options = json!({"path": path, "delimiter": ",", "header": true, "empty_is_null": true,
        "mapping": [{"field": 0, "column": "id"}, {"field": 1, "column": "name"}]});
    bridge.send(
        "import",
        "import-csv",
        json!(["a", "main", table, "s", options]),
    );
    assert_eq!(bridge.expect("import")["data"], 2);
    bridge.send("history", "list-history", json!(["", 50]));
    let history = bridge.expect("history")["data"].to_string();
    assert!(!history.contains("INSERT"), "{history}");
}

#[test]
fn read_only_connection_refuses_every_change_test() {
    let mut bridge = Bridge::start("read-only");
    bridge.query("tab", "CREATE TABLE t (id INTEGER)");
    let mut input = json!({"id": "a", "name": "a", "driver": "SQLite", "host": "", "port": 0,
        "username": "", "database": bridge.dir.join("app.db"), "ssl": false,
        "options": {"color": "red"}});
    bridge.send("paint", "save-connection", json!([input.to_string()]));
    assert_eq!(bridge.expect("paint")["data"]["reconnect"], false);
    input["options"]["read_only"] = json!(true);
    bridge.send("lock", "save-connection", json!([input.to_string()]));
    assert_eq!(bridge.expect("lock")["data"]["reconnect"], true);

    assert!(bridge.query("tab", "INSERT INTO t VALUES (1)")["error"].is_string());
    let table = json!({"name": "t"});
    let insert = json!([{"op": "insert", "values": []}]);
    for (command, args) in [
        ("save-rows", json!(["a", "main", table, "s", insert])),
        ("run-ddl", json!(["a", "main", ["DROP TABLE t"], "s"])),
        ("create-database", json!(["a", "x"])),
    ] {
        bridge.send(command, command, args);
        let answer = bridge.expect(command);
        let error = answer["error"].as_str().unwrap_or_default();
        assert!(error.contains("read-only"), "{answer}");
    }
    let count = bridge.query("tab", "SELECT count(*) FROM t");
    assert_eq!(count["data"]["rows"], json!([["0"]]));
}
