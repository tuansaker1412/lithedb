use lithedb_core::config::connection::{ConnectionConfig, ConnectionStore};
use lithedb_core::ssh::TunnelError;
use lithedb_core::state::app_state::AppState;
use lithedb_core::state::runtime::runtime;
use serde::Serialize;

use crate::payloads::ConnectionInput;
use crate::tunnel;

pub fn print_json<T: Serialize>(value: &T) -> Result<(), String> {
    let json = serde_json::to_string(value).map_err(|err| err.to_string())?;
    println!("{json}");
    Ok(())
}

pub fn parse_connection_input(payload: &str) -> Result<ConnectionInput, String> {
    serde_json::from_str(payload).map_err(|err| err.to_string())
}

pub fn connection_config_from_input(input: &ConnectionInput) -> ConnectionConfig {
    ConnectionConfig {
        id: input
            .id
            .clone()
            .unwrap_or_else(|| uuid::Uuid::new_v4().to_string()),
        name: input.name.clone(),
        driver: input.driver.clone(),
        host: input.host.clone(),
        port: input.port,
        username: input.username.clone(),
        password: String::new(),
        database: input.database.clone(),
        ssl: input.ssl,
        options: input.options.clone(),
    }
}

pub fn resolve_password(input: &ConnectionInput) -> Result<String, String> {
    if let Some(password) = &input.password {
        if !password.is_empty() {
            return Ok(password.clone());
        }
    }

    let Some(connection_id) = input.id.as_deref() else {
        return Ok(String::new());
    };

    let store = ConnectionStore::new().map_err(|err| err.to_string())?;
    store
        .load_password(connection_id)
        .map_err(|err| err.to_string())
}

fn resolve_ssh_secret(input: &ConnectionInput) -> Result<String, String> {
    match input.id.as_deref() {
        Some(id) if input.ssh_secret.is_empty() => {
            let store = ConnectionStore::new().map_err(|err| err.to_string())?;
            Ok(store.load_ssh_secret(id))
        }
        _ => Ok(input.ssh_secret.clone()),
    }
}

/// Connects once with settings that may not be saved yet.
pub fn test_input(input: &ConnectionInput, trusted: Option<&str>) -> Result<(), TunnelError> {
    let config = connection_config_from_input(input);
    let password = resolve_password(input)?;
    let secret = resolve_ssh_secret(input)?;
    runtime().block_on(async {
        let tunnel = tunnel::open(&config, &secret, trusted).await?;
        let config = tunnel::through(tunnel.as_ref(), &config);
        AppState::test_connection(config, password).await?;
        Ok(())
    })
}

pub fn with_connected_state<T, F, Fut>(connection_id: &str, f: F) -> Result<T, String>
where
    F: FnOnce(AppState, ConnectionConfig) -> Fut,
    Fut: std::future::Future<Output = Result<T, String>>,
{
    let store = ConnectionStore::new().map_err(|err| err.to_string())?;
    let connections = store.load().map_err(|err| err.to_string())?;
    let state = AppState::new(connections);
    let connection = state
        .get_connection(connection_id)
        .ok_or_else(|| format!("connection not found: {connection_id}"))?;
    let password = store
        .load_password(connection_id)
        .map_err(|err| err.to_string())?;

    let secret = store.load_ssh_secret(connection_id);
    runtime().block_on(async move {
        let tunnel = tunnel::open(&connection, &secret, None)
            .await
            .map_err(|error| error.message)?;
        let connection = tunnel::through(tunnel.as_ref(), &connection);
        state.connect(&connection, &password).await?;
        let result = f(state.clone(), connection.clone()).await;
        state.disconnect().await;
        result
    })
}
