use lithedb_core::config::connection::ConnectionConfig;
use lithedb_core::ssh::{Tunnel, TunnelError};

/// Opens the SSH tunnel of a connection, if it has one.
pub async fn open(
    config: &ConnectionConfig,
    secret: &str,
    trusted: Option<&str>,
) -> Result<Option<Tunnel>, TunnelError> {
    let Some(ssh) = &config.options.ssh else {
        return Ok(None);
    };
    config.check()?;
    let helper = std::env::current_exe().map_err(|e| e.to_string())?;
    let tunnel = Tunnel::open(ssh, secret, trusted, &config.host, config.port, &helper);
    Ok(Some(tunnel.await?))
}

/// The configuration for a driver that connects through the tunnel.
pub fn through(tunnel: Option<&Tunnel>, config: &ConnectionConfig) -> ConnectionConfig {
    let mut config = config.clone();
    if let Some(tunnel) = tunnel {
        config.host = "127.0.0.1".to_string();
        config.port = tunnel.port();
    }
    config
}
