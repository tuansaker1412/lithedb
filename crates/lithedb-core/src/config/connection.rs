use serde::{Deserialize, Serialize};
use std::fs;
use std::io;
use std::path::PathBuf;

use crate::config::crypto;
use crate::config::paths;
use crate::config::private_file;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub enum DriverType {
    PostgreSQL,
    MySQL,
    SQLite,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct ConnectionConfig {
    pub id: String,
    pub name: String,
    pub driver: DriverType,
    pub host: String,
    pub port: u16,
    pub username: String,
    #[serde(skip)]
    pub password: String,
    pub database: String,
    /// Older versions only know this switch. New code uses `ssl_mode()`.
    pub ssl: bool,
    #[serde(default)]
    pub options: ConnectionOptions,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct ConnectionOptions {
    pub ssl_mode: Option<SslMode>,
    /// Certificate authority that signed the certificate of the server. Without one, the
    /// authorities of the system are used.
    pub ssl_ca_file: String,
    pub ssl_certificate_file: String,
    pub ssl_key_file: String,
    pub ssh: Option<SshConfig>,
    pub read_only: bool,
    pub color: String,
    pub folder: String,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum SslMode {
    Disable,
    /// Encrypted, but the server is not checked.
    Require,
    VerifyCa,
    /// Also checks that the certificate belongs to the host.
    VerifyFull,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct SshConfig {
    /// A host name, or a name from `~/.ssh/config`.
    pub host: String,
    /// 0 leaves the port to the SSH configuration.
    pub port: u16,
    pub username: String,
    pub auth: SshAuth,
    pub key_file: String,
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum SshAuth {
    /// The agent and the keys of the SSH configuration.
    #[default]
    Default,
    Key,
    Password,
}

impl ConnectionConfig {
    pub fn ssl_mode(&self) -> SslMode {
        self.options.ssl_mode.unwrap_or(if self.ssl {
            SslMode::Require
        } else {
            SslMode::Disable
        })
    }

    /// True when both connect to the same server in the same way.
    pub fn connects_like(&self, other: &Self) -> bool {
        let plain = |config: &Self| {
            let mut config = config.clone();
            config.name.clear();
            config.options.color.clear();
            config.options.folder.clear();
            // Files of older versions only have the switch.
            config.options.ssl_mode = Some(config.ssl_mode());
            config.ssl = false;
            config
        };
        plain(self) == plain(other)
    }

    /// Finds mistakes that would otherwise surface as an unclear connection error.
    pub fn check(&self) -> Result<(), String> {
        let options = &self.options;
        if self.driver == DriverType::SQLite || self.ssl_mode() == SslMode::Disable {
            return Ok(());
        }
        if options.ssh.is_some() && self.ssl_mode() == SslMode::VerifyFull {
            return Err(
                "Through an SSH tunnel the host name in the certificate cannot be checked. Use \
                 the SSL mode that verifies only the certificate authority."
                    .to_string(),
            );
        }
        let read = |path: &str| {
            fs::read_to_string(path).map_err(|e| format!("Could not read \"{path}\": {e}"))
        };
        for path in [&options.ssl_ca_file, &options.ssl_certificate_file] {
            if !path.is_empty() && !read(path)?.contains("-----BEGIN CERTIFICATE-----") {
                return Err(format!("\"{path}\" is not a certificate in PEM format"));
            }
        }
        match (
            options.ssl_certificate_file.is_empty(),
            options.ssl_key_file.is_empty(),
        ) {
            (true, true) => return Ok(()),
            (false, false) => {}
            _ => return Err("A client certificate and its key are needed together".to_string()),
        }
        let path = &options.ssl_key_file;
        if !read(path)?.contains("-----BEGIN PRIVATE KEY-----") {
            return Err(format!(
                "The client key must be in PKCS#8 format without a password. Convert it with: \
                 openssl pkcs8 -topk8 -nocrypt -in \"{path}\" -out client-key.pem"
            ));
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
struct ConnectionFile {
    connections: Vec<ConnectionConfig>,
}

pub struct ConnectionStore {
    path: PathBuf,
}

impl ConnectionStore {
    pub fn new() -> io::Result<Self> {
        Ok(Self {
            path: paths::prepare_config_file("connections.json")?,
        })
    }

    pub fn from_path(path: PathBuf) -> Self {
        Self { path }
    }

    pub fn load(&self) -> io::Result<Vec<ConnectionConfig>> {
        if !self.path.exists() {
            return Ok(Vec::new());
        }

        let content = fs::read_to_string(&self.path)?;
        let data = serde_json::from_str::<ConnectionFile>(&content)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e.to_string()))?;
        Ok(data.connections)
    }

    pub fn save(&self, connections: &[ConnectionConfig]) -> io::Result<()> {
        let parent = self
            .path
            .parent()
            .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "invalid config path"))?;
        fs::create_dir_all(parent)?;

        let data = ConnectionFile {
            connections: connections.to_vec(),
        };
        let json = serde_json::to_string_pretty(&data)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e.to_string()))?;
        private_file::replace(&self.path, json.as_bytes())
    }

    pub fn delete_all(&self) -> io::Result<()> {
        if self.path.exists() {
            fs::remove_file(&self.path)?;
        }
        Ok(())
    }

    pub fn save_password(&self, id: &str, password: &str) -> io::Result<()> {
        crypto::store_password(id, password).map_err(io::Error::other)
    }

    pub fn load_password(&self, id: &str) -> io::Result<String> {
        Ok(crypto::load_password(id).unwrap_or_default())
    }

    /// The password for the SSH server, or for the private key.
    pub fn save_ssh_secret(&self, id: &str, secret: &str) -> io::Result<()> {
        crypto::store_password(&ssh_secret_id(id), secret).map_err(io::Error::other)
    }

    pub fn load_ssh_secret(&self, id: &str) -> String {
        crypto::load_password(&ssh_secret_id(id)).unwrap_or_default()
    }

    pub fn delete_password(&self, id: &str) -> io::Result<()> {
        crypto::delete_password(&ssh_secret_id(id)).map_err(io::Error::other)?;
        crypto::delete_password(id).map_err(io::Error::other)
    }

    pub fn path(&self) -> &PathBuf {
        &self.path
    }
}

fn ssh_secret_id(id: &str) -> String {
    format!("{id}:ssh")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample(id: &str, password: &str) -> ConnectionConfig {
        ConnectionConfig {
            id: id.to_string(),
            name: format!("conn-{id}"),
            driver: DriverType::PostgreSQL,
            host: "localhost".to_string(),
            port: 5432,
            username: "user".to_string(),
            password: password.to_string(),
            database: "app".to_string(),
            ssl: false,
            options: Default::default(),
        }
    }

    #[test]
    fn save_load_round_trip_without_serializing_password() {
        let tempdir = std::env::temp_dir().join(format!("lithedb-test-{}", std::process::id()));
        let _ = fs::create_dir_all(&tempdir);
        let file = tempdir.join("connections.json");
        let store = ConnectionStore::from_path(file.clone());

        let input = vec![sample("a", "secret-a"), sample("b", "secret-b")];
        store.save(&input).expect("save failed");

        let raw = fs::read_to_string(file).expect("read failed");
        assert!(!raw.contains("secret-a"));
        assert!(!raw.contains("secret-b"));

        let loaded = store.load().expect("load failed");
        assert_eq!(loaded.len(), 2);
        assert_eq!(loaded[0].id, "a");
        assert_eq!(loaded[0].password, "");

        let _ = fs::remove_dir_all(&tempdir);
    }

    #[test]
    fn older_files_keep_their_ssl_setting_test() {
        let json = r#"{"id": "a", "name": "a", "driver": "PostgreSQL", "host": "h", "port": 1,
            "username": "u", "database": "", "ssl": true}"#;
        let config: ConnectionConfig = serde_json::from_str(json).expect("config");
        assert_eq!(config.ssl_mode(), SslMode::Require);
        assert!(!config.options.read_only && config.options.ssh.is_none());
        let mut painted = config.clone();
        painted.options.color = "red".to_string();
        painted.options.ssl_mode = Some(SslMode::Require);
        assert!(config.connects_like(&painted));
        painted.options.read_only = true;
        assert!(!config.connects_like(&painted));
    }

    #[test]
    fn certificate_mistakes_are_explained_test() {
        let mut config = sample("a", "");
        config.options.ssl_mode = Some(SslMode::VerifyFull);
        assert!(config.check().is_ok());
        config.options.ssl_certificate_file = "/nonexistent".to_string();
        assert!(config.check().is_err());
        config.options.ssl_certificate_file.clear();
        config.options.ssh = Some(SshConfig::default());
        assert!(config.check().is_err());
    }
}
