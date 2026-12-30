//! Needs the servers of `lithedb-docs/tools/test-servers/up.sh`.
#![cfg(target_os = "linux")]

use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

struct Bridge {
    child: Child,
    stdin: ChildStdin,
    responses: Receiver<Value>,
    dir: PathBuf,
}

fn ssh_dir() -> PathBuf {
    PathBuf::from(std::env::var("TEST_SSH_DIR").expect("TEST_SSH_DIR"))
}

fn port() -> u16 {
    let port = std::env::var("TEST_SSH_PORT").expect("TEST_SSH_PORT");
    port.parse().expect("port")
}

fn settings(auth: &str, key: &str) -> Value {
    let key = if key.is_empty() {
        String::new()
    } else {
        ssh_dir().join(key).to_string_lossy().into_owned()
    };
    json!({"id": "inner", "name": "inner", "driver": "PostgreSQL", "host": "lithedb-test-inner",
        "port": 5432, "username": "user", "database": "db", "ssl": false,
        "options": {"ssh": {"host": "127.0.0.1", "port": port(), "username": "tunnel",
            "auth": auth, "key_file": key}}})
}

impl Bridge {
    /// The bridge gets a `known_hosts` of its own, which starts empty.
    fn start(name: &str) -> Self {
        let dir = std::env::temp_dir().join(format!("lithedb-ssh-{name}-{}", std::process::id()));
        fs::create_dir_all(dir.join("lithedb")).expect("dir");
        let connections = json!({"connections": [settings("key", "plain")]});
        fs::write(
            dir.join("lithedb/connections.json"),
            connections.to_string(),
        )
        .expect("config");
        let ssh = dir.join("ssh");
        let script = format!(
            "#!/bin/sh\nexec ssh -F none -o UserKnownHostsFile={}/known_hosts \
             -o GlobalKnownHostsFile=/dev/null -o IdentityAgent=none \"$@\"\n",
            dir.display()
        );
        fs::write(&ssh, script).expect("script");
        Command::new("chmod")
            .arg("+x")
            .arg(&ssh)
            .status()
            .expect("chmod");
        let mut child = Command::new(env!("CARGO_BIN_EXE_lithedb-bridge"))
            .arg("--daemon")
            .env("XDG_CONFIG_HOME", &dir)
            .env("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent")
            .env("LITHEDB_SSH_BIN", &ssh)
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

    fn call(&mut self, command: &str, args: Value) -> Value {
        let request = json!({"id": command, "command": command, "args": args});
        writeln!(self.stdin, "{request}").expect("write request");
        let response = self.responses.recv_timeout(Duration::from_secs(20));
        response.expect("response")
    }

    /// Accepts the key of the server, like the user does.
    fn trust(&mut self) {
        let answer = self.call("connect-connection", json!(["inner"]));
        let fingerprint = answer["host_key"]["fingerprint"].clone();
        assert!(fingerprint.is_string(), "{answer}");
        let wrong = self.call("connect-connection", json!(["inner", "SHA256:wrong"]));
        assert_eq!(wrong["host_key"]["fingerprint"], fingerprint, "{wrong}");
        let connected = self.call("connect-connection", json!(["inner", fingerprint]));
        assert_eq!(connected["data"], true, "{connected}");
    }

    fn query(&mut self, sql: &str) -> Value {
        self.call("execute-query", json!(["inner", "db", sql, "tab"]))
    }

    fn ssh_processes(&self) -> usize {
        let pattern = format!("ssh.*{}/known_hosts", self.dir.display());
        let output = Command::new("pgrep").args(["-fc", &pattern]).output();
        let count = String::from_utf8(output.expect("pgrep").stdout).expect("count");
        count.trim().parse().expect("number")
    }

    fn wait_for_ssh_to_end(&self) {
        let start = Instant::now();
        while self.ssh_processes() > 0 {
            assert!(start.elapsed() < Duration::from_secs(5), "ssh still runs");
            std::thread::sleep(Duration::from_millis(50));
        }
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
#[ignore]
fn tunnel_reaches_an_inner_server_and_recovers_test() {
    let mut bridge = Bridge::start("inner");
    bridge.trust();
    assert_eq!(bridge.ssh_processes(), 1);
    let answer = bridge.query("SELECT 1");
    assert_eq!(answer["data"]["rows"], json!([["1"]]), "{answer}");

    // The network drops: the tab reports it once, and the next run gets a new tunnel.
    let pattern = format!("ssh.*{}/known_hosts", bridge.dir.display());
    Command::new("pkill")
        .args(["-f", &pattern])
        .status()
        .expect("pkill");
    bridge.wait_for_ssh_to_end();
    assert!(bridge.query("SELECT 2")["error"].is_string());
    let answer = bridge.query("SELECT 3");
    assert_eq!(answer["data"]["rows"], json!([["3"]]), "{answer}");
    let tables = bridge.call("list-objects", json!(["inner", "db", "public", "tables"]));
    assert_eq!(tables["data"], json!([]), "{tables}");

    bridge.call("disconnect-connection", json!(["inner"]));
    bridge.wait_for_ssh_to_end();
}

#[test]
#[ignore]
fn tunnel_ends_with_a_killed_bridge_test() {
    let mut bridge = Bridge::start("killed");
    bridge.trust();
    assert_eq!(bridge.ssh_processes(), 1);
    bridge.child.kill().expect("kill");
    bridge.wait_for_ssh_to_end();
}

#[test]
#[ignore]
fn every_way_to_log_in_test() {
    let mut bridge = Bridge::start("auth");
    bridge.trust();
    let mut test = |auth: &str, key: &str, secret: &str| {
        let mut input = settings(auth, key);
        input["id"] = Value::Null;
        input["ssh_secret"] = json!(secret);
        bridge.call("test-connection", json!([input.to_string(), "test"]))
    };
    for (auth, key, secret, works) in [
        ("password", "", "ssh pass", true),
        ("password", "", "wrong", false),
        ("password", "", "", false),
        ("key", "plain", "", true),
        ("key", "locked", "key pass", true),
        ("key", "locked", "wrong", false),
        ("default", "", "", false),
    ] {
        let answer = test(auth, key, secret);
        assert_eq!(
            answer["data"] == true,
            works,
            "{auth} {key} {secret}: {answer}"
        );
        if !works {
            let error = answer["error"].as_str().unwrap_or_default();
            assert!(error.starts_with("SSH: "), "{answer}");
        }
    }
}

#[test]
#[ignore]
fn changed_host_key_is_refused_test() {
    let mut bridge = Bridge::start("changed");
    bridge.trust();
    bridge.call("disconnect-connection", json!(["inner"]));
    let known = bridge.dir.join("known_hosts");
    let name = format!("[127.0.0.1]:{}", port());
    let other = fs::read_to_string(ssh_dir().join("plain.pub")).expect("key");
    fs::write(&known, format!("{name} {other}")).expect("known_hosts");
    let answer = bridge.call("connect-connection", json!(["inner", "SHA256:any"]));
    let error = answer["error"].as_str().unwrap_or_default();
    assert!(error.contains("has changed"), "{answer}");
    assert!(answer.get("host_key").is_none());
}

#[test]
#[ignore]
fn a_hanging_connection_test_can_be_cancelled_test() {
    let mut bridge = Bridge::start("cancel");
    let mut input = settings("key", "plain");
    // Reserved for documentation, so nothing answers.
    input["options"]["ssh"]["host"] = json!("192.0.2.1");
    let args = json!([input.to_string(), "test"]);
    let request = json!({"id": "slow", "command": "test-connection", "args": args});
    writeln!(bridge.stdin, "{request}").expect("write");
    std::thread::sleep(Duration::from_millis(500));
    let start = Instant::now();
    bridge.call("cancel-connect", json!(["test"]));
    let answer = bridge.responses.recv_timeout(Duration::from_secs(3));
    assert!(answer.expect("answer")["error"].is_string());
    assert!(start.elapsed() < Duration::from_secs(3));
}
