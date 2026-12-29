use std::io;
use std::path::PathBuf;

use serde_json::Value;

use crate::config::{paths, private_file};

fn path() -> io::Result<PathBuf> {
    paths::prepare_config_file("workspace.json")
}

/// The open SQL tabs. The frontend owns the layout of the value.
pub fn load() -> Value {
    path()
        .and_then(std::fs::read_to_string)
        .ok()
        .and_then(|content| serde_json::from_str(&content).ok())
        .unwrap_or(Value::Null)
}

pub fn save(workspace: &Value) -> io::Result<()> {
    private_file::replace(&path()?, workspace.to_string().as_bytes())
}
