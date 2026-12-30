//! SSH tunnels through the OpenSSH client of the system, which brings the user's own
//! `~/.ssh/config`, keys, agent and `known_hosts`.
//!
//! `ssh` runs below two helpers that live in the bridge binary: a guard that ends `ssh` when
//! the bridge goes away for any reason, and an askpass program that answers its questions.

use std::io::{BufRead, BufReader, Read};
use std::net::{Ipv4Addr, SocketAddr, TcpListener, TcpStream};
use std::path::Path;
use std::process::{Child, Command, ExitCode, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use serde::Serialize;

use crate::config::connection::{SshAuth, SshConfig};

const GUARD_ARG: &str = "--ssh-guard";
const ASKPASS_ENV: &str = "LITHEDB_SSH_ASKPASS";
const SECRET_ENV: &str = "LITHEDB_SSH_SECRET";
const TRUST_ENV: &str = "LITHEDB_SSH_TRUST";
const PROGRAM_ENV: &str = "LITHEDB_SSH_BIN";
const HOST_KEY_MARK: &str = "lithedb-host-key:";
const OPEN_TIMEOUT: Duration = Duration::from_secs(45);
const POLL: Duration = Duration::from_millis(50);

/// The key of a server that is not in `known_hosts` yet.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct HostKey {
    /// The question of `ssh`, with the name of the server and its fingerprint.
    pub prompt: String,
    pub fingerprint: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TunnelError {
    pub message: String,
    pub host_key: Option<HostKey>,
}

impl From<String> for TunnelError {
    fn from(message: String) -> Self {
        Self {
            message,
            host_key: None,
        }
    }
}

/// A forwarded port. Dropping it ends the `ssh` process.
pub struct Tunnel {
    guard: Mutex<Child>,
    port: u16,
}

impl Tunnel {
    pub fn port(&self) -> u16 {
        self.port
    }

    pub fn is_alive(&self) -> bool {
        let mut guard = self.guard.lock().unwrap_or_else(|e| e.into_inner());
        matches!(guard.try_wait(), Ok(None))
    }

    /// Connects to the SSH server and forwards a local port to `host` and `port` as seen from
    /// there. `helper` is a program that calls [`run_helper`] first. A server that is not known
    /// yet is only accepted when its fingerprint is `trusted`.
    pub async fn open(
        ssh: &SshConfig,
        secret: &str,
        trusted: Option<&str>,
        host: &str,
        port: u16,
        helper: &Path,
    ) -> Result<Self, TunnelError> {
        let local_port = free_port()?;
        let mut guard = Command::new(helper)
            .arg(GUARD_ARG)
            .args(ssh_arguments(ssh, local_port, host, port)?)
            .env(ASKPASS_ENV, "1")
            .env(SECRET_ENV, secret)
            .env(TRUST_ENV, trusted.unwrap_or_default())
            .env("SSH_ASKPASS", helper)
            .env("SSH_ASKPASS_REQUIRE", "force")
            // Versions before 8.4 only use askpass when a display is set.
            .env(
                "DISPLAY",
                std::env::var("DISPLAY").unwrap_or_else(|_| ":0".to_string()),
            )
            .stdin(Stdio::piped())
            .stdout(Stdio::null())
            .stderr(Stdio::piped())
            .spawn()
            .map_err(|e| format!("Could not start the SSH tunnel: {e}"))?;
        let output = guard.stderr.take().map(read_in_background);
        // From here on, leaving early drops the tunnel and ends the process.
        let tunnel = Self {
            guard: Mutex::new(guard),
            port: local_port,
        };
        let address = SocketAddr::from((Ipv4Addr::LOCALHOST, local_port));
        let deadline = Instant::now() + OPEN_TIMEOUT;
        loop {
            if !tunnel.is_alive() {
                let output = output.and_then(|o| o.join().ok()).unwrap_or_default();
                return Err(explain(ssh, &output));
            }
            // The port opens once the server accepted the login.
            if TcpStream::connect_timeout(&address, POLL).is_ok() {
                return Ok(tunnel);
            }
            if Instant::now() > deadline {
                return Err(
                    format!("The SSH server \"{}\" did not answer in time", ssh.host).into(),
                );
            }
            tokio::time::sleep(POLL).await;
        }
    }
}

impl Drop for Tunnel {
    fn drop(&mut self) {
        let guard = self.guard.get_mut().unwrap_or_else(|e| e.into_inner());
        // The guard ends ssh and itself when its input closes.
        drop(guard.stdin.take());
        let deadline = Instant::now() + Duration::from_secs(1);
        while matches!(guard.try_wait(), Ok(None)) {
            if Instant::now() > deadline {
                let _ = guard.kill();
                let _ = guard.wait();
                return;
            }
            thread::sleep(Duration::from_millis(10));
        }
    }
}

fn free_port() -> Result<u16, String> {
    TcpListener::bind((Ipv4Addr::LOCALHOST, 0))
        .and_then(|listener| listener.local_addr())
        .map(|address| address.port())
        .map_err(|e| format!("Could not find a free local port: {e}"))
}

fn read_in_background(mut output: impl Read + Send + 'static) -> JoinHandle<String> {
    thread::spawn(move || {
        let mut text = Vec::new();
        let _ = output.read_to_end(&mut text);
        String::from_utf8_lossy(&text).into_owned()
    })
}

fn ssh_arguments(
    ssh: &SshConfig,
    local_port: u16,
    host: &str,
    port: u16,
) -> Result<Vec<String>, String> {
    let server = ssh.host.trim();
    if server.is_empty() {
        return Err("Enter the host of the SSH server".to_string());
    }
    // `ssh` would read these as options.
    if server.starts_with('-') || ssh.username.trim().starts_with('-') {
        return Err("The SSH host and user name cannot start with a dash".to_string());
    }
    if host.is_empty() || host.contains(char::is_whitespace) {
        return Err("Enter the database host as seen from the SSH server".to_string());
    }
    let host = if host.contains(':') && !host.starts_with('[') {
        format!("[{host}]")
    } else {
        host.to_string()
    };
    let mut args = vec!["-N".to_string(), "-T".to_string()];
    let mut option = |value: &str| args.extend(["-o".to_string(), value.to_string()]);
    option("LogLevel=ERROR");
    option("ExitOnForwardFailure=yes");
    option("ConnectTimeout=15");
    option("ServerAliveInterval=30");
    option("ServerAliveCountMax=3");
    option("NumberOfPasswordPrompts=1");
    // A shared connection would outlive this process.
    option("ControlMaster=no");
    option("ControlPath=none");
    match ssh.auth {
        SshAuth::Default => {}
        SshAuth::Key => option("PreferredAuthentications=publickey"),
        SshAuth::Password => {
            option("PreferredAuthentications=password,keyboard-interactive");
            option("PubkeyAuthentication=no");
        }
    }
    if ssh.auth == SshAuth::Key {
        if ssh.key_file.trim().is_empty() {
            return Err("Choose the private key for the SSH server".to_string());
        }
        option("IdentitiesOnly=yes");
        args.extend(["-i".to_string(), ssh.key_file.trim().to_string()]);
    }
    if ssh.port != 0 {
        args.extend(["-p".to_string(), ssh.port.to_string()]);
    }
    if !ssh.username.trim().is_empty() {
        args.extend(["-l".to_string(), ssh.username.trim().to_string()]);
    }
    args.extend([
        "-L".to_string(),
        format!("127.0.0.1:{local_port}:{host}:{port}"),
        "--".to_string(),
        server.to_string(),
    ]);
    Ok(args)
}

fn explain(ssh: &SshConfig, output: &str) -> TunnelError {
    let server = ssh.host.trim();
    let host_key = output
        .lines()
        .find_map(|line| line.trim().strip_prefix(HOST_KEY_MARK))
        .and_then(|json| serde_json::from_str::<String>(json).ok())
        .map(|prompt| HostKey {
            fingerprint: fingerprint(&prompt).unwrap_or_default().to_string(),
            prompt,
        })
        .filter(|key| !key.fingerprint.is_empty());
    if host_key.is_some() {
        return TunnelError {
            message: format!(
                "The SSH server \"{server}\" is not trusted yet. Connect again to check its key."
            ),
            host_key,
        };
    }
    if output.contains("IDENTIFICATION HAS CHANGED") {
        return format!(
            "The key of the SSH server \"{server}\" has changed. Someone may be intercepting the \
             connection. If the server was reinstalled, remove its old key with: \
             ssh-keygen -R \"{server}\""
        )
        .into();
    }
    let lines: Vec<&str> = output
        .lines()
        .map(str::trim)
        .filter(|line| !line.is_empty())
        .collect();
    if lines.is_empty() {
        return format!("The connection to the SSH server \"{server}\" was closed").into();
    }
    format!("SSH: {}", lines.join("\n")).into()
}

fn fingerprint(prompt: &str) -> Option<&str> {
    let start = prompt.find("SHA256:")?;
    let rest = &prompt[start..];
    let end = rest
        .find(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, ':' | '+' | '/' | '=')))
        .unwrap_or(rest.len());
    Some(&rest[..end])
}

/// Runs this process as one of the tunnel helpers when it was started as such.
pub fn run_helper() -> Option<ExitCode> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some(GUARD_ARG) {
        return Some(run_guard(&args[1..]));
    }
    if std::env::var_os(ASKPASS_ENV).is_some() {
        return Some(answer(args.first().map(String::as_str).unwrap_or_default()));
    }
    None
}

fn run_guard(args: &[String]) -> ExitCode {
    let program = std::env::var(PROGRAM_ENV).unwrap_or_else(|_| "ssh".to_string());
    let mut ssh = match Command::new(&program)
        .args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .spawn()
    {
        Ok(ssh) => ssh,
        Err(error) => {
            eprintln!(
                "The OpenSSH client \"{program}\" could not be started. Install it to use SSH \
                 tunnels. ({error})"
            );
            return ExitCode::FAILURE;
        }
    };
    let closed = Arc::new(AtomicBool::new(false));
    let signal = closed.clone();
    thread::spawn(move || {
        let _ = std::io::stdin().read_to_end(&mut Vec::new());
        signal.store(true, Ordering::SeqCst);
    });
    loop {
        if closed.load(Ordering::SeqCst) {
            let _ = ssh.kill();
            let _ = ssh.wait();
            return ExitCode::SUCCESS;
        }
        match ssh.try_wait() {
            Ok(None) => thread::sleep(POLL),
            Ok(Some(status)) if status.success() => return ExitCode::SUCCESS,
            _ => return ExitCode::FAILURE,
        }
    }
}

/// Answers a question of `ssh`. The answer goes to standard output.
fn answer(prompt: &str) -> ExitCode {
    let variable = |name: &str| std::env::var(name).unwrap_or_default();
    if prompt.contains("(yes/no") {
        let trusted = variable(TRUST_ENV);
        let known = fingerprint(prompt).is_some_and(|f| !trusted.is_empty() && f == trusted);
        if !known {
            let prompt = serde_json::Value::from(prompt.trim());
            eprintln!("{HOST_KEY_MARK}{prompt}");
        }
        println!("{}", if known { "yes" } else { "no" });
        return ExitCode::SUCCESS;
    }
    let secret = variable(SECRET_ENV);
    if secret.is_empty() {
        return ExitCode::FAILURE;
    }
    println!("{secret}");
    ExitCode::SUCCESS
}

/// The names in `~/.ssh/config` that can be used as a host.
pub fn configured_hosts() -> Vec<String> {
    let Some(home) = directories::UserDirs::new() else {
        return Vec::new();
    };
    let Ok(file) = std::fs::File::open(home.home_dir().join(".ssh").join("config")) else {
        return Vec::new();
    };
    host_names(BufReader::new(file))
}

fn host_names(config: impl BufRead) -> Vec<String> {
    let mut hosts = Vec::new();
    for line in config.lines().map_while(Result::ok) {
        let mut words = line.split([' ', '\t', '=']).filter(|w| !w.is_empty());
        if !words.next().is_some_and(|w| w.eq_ignore_ascii_case("host")) {
            continue;
        }
        for name in words {
            let name = name.trim_matches('"');
            if !name.contains(['*', '?', '!']) && !hosts.iter().any(|h| h == name) {
                hosts.push(name.to_string());
            }
        }
    }
    hosts
}

#[cfg(test)]
mod tests {
    use super::*;

    fn config() -> SshConfig {
        SshConfig {
            host: "bastion".to_string(),
            ..SshConfig::default()
        }
    }

    #[test]
    fn arguments_never_turn_into_options_test() {
        for (host, username) in [("-oProxyCommand=x", ""), ("bastion", "-x"), (" ", "")] {
            let ssh = SshConfig {
                host: host.to_string(),
                username: username.to_string(),
                ..config()
            };
            assert!(ssh_arguments(&ssh, 1, "db", 2).is_err(), "{host}");
        }
        let args = ssh_arguments(&config(), 1000, "::1", 5432).expect("args");
        assert!(args.contains(&"127.0.0.1:1000:[::1]:5432".to_string()));
        assert_eq!(args[args.len() - 2..], ["--", "bastion"]);
    }

    #[test]
    fn unknown_host_key_is_reported_with_its_fingerprint_test() {
        let prompt = "The authenticity of host 'h' can't be established.\n\
             ED25519 key fingerprint is SHA256:ab+/9.\nAre you sure (yes/no/[fingerprint])?";
        let output = format!(
            "{HOST_KEY_MARK}{}\nHost key verification failed.\n",
            serde_json::Value::from(prompt)
        );
        let error = explain(&config(), &output);
        assert_eq!(error.host_key.expect("key").fingerprint, "SHA256:ab+/9");
        let error = explain(&config(), "\nPermission denied (publickey).\r\n");
        assert_eq!(error.message, "SSH: Permission denied (publickey).");
    }

    #[test]
    fn hosts_are_read_from_the_config_test() {
        let text = "Host prod  staging\n  HostName x\nHost *\nhost=one\nMatch host y\n";
        assert_eq!(host_names(text.as_bytes()), ["prod", "staging", "one"]);
    }
}
