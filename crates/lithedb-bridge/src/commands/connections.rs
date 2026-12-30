use lithedb_core::config::connection::ConnectionStore;

use crate::payloads::ConnectionSummary;
use crate::support::{connection_config_from_input, parse_connection_input, test_input};

pub fn list_connections() -> Result<Vec<ConnectionSummary>, String> {
    let store = ConnectionStore::new().map_err(|err| err.to_string())?;
    let connections = store.load().map_err(|err| err.to_string())?;
    Ok(connections
        .into_iter()
        .map(ConnectionSummary::from)
        .collect())
}

pub fn test_connection(payload: &str) -> Result<bool, String> {
    let input = parse_connection_input(payload)?;
    test_input(&input, None).map_err(|error| error.message)?;
    Ok(true)
}

pub fn save_connection(payload: &str) -> Result<ConnectionSummary, String> {
    let input = parse_connection_input(payload)?;
    let store = ConnectionStore::new().map_err(|err| err.to_string())?;
    let mut connections = store.load().map_err(|err| err.to_string())?;
    let config = connection_config_from_input(&input);

    if let Some(index) = connections
        .iter()
        .position(|existing| existing.id == config.id)
    {
        connections[index] = config.clone();
    } else {
        connections.push(config.clone());
    }

    store.save(&connections).map_err(|err| err.to_string())?;

    if input.save_password.unwrap_or(false) {
        store
            .save_password(&config.id, input.password.as_deref().unwrap_or_default())
            .map_err(|err| err.to_string())?;
    }

    if !input.ssh_secret.is_empty() {
        store
            .save_ssh_secret(&config.id, &input.ssh_secret)
            .map_err(|err| err.to_string())?;
    }

    Ok(config.into())
}

pub fn delete_connection(connection_id: &str) -> Result<bool, String> {
    let store = ConnectionStore::new().map_err(|err| err.to_string())?;
    let mut connections = store.load().map_err(|err| err.to_string())?;
    const NOT_FOUND: &str = "connection not found";
    let original_len = connections.len();
    connections.retain(|connection| connection.id != connection_id);
    if connections.len() == original_len {
        return Err(NOT_FOUND.to_string());
    }
    store.save(&connections).map_err(|err| err.to_string())?;
    store
        .delete_password(connection_id)
        .map_err(|err| err.to_string())?;
    Ok(true)
}
