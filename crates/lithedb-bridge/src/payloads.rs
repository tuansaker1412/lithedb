use lithedb_core::config::connection::{ConnectionConfig, ConnectionOptions, DriverType};
use lithedb_core::db::driver::{ColumnInfo, ForeignKeyInfo, IndexInfo};
use serde::{Deserialize, Serialize};

#[derive(Serialize)]
pub struct ConnectionSummary {
    pub id: String,
    pub name: String,
    pub driver: String,
    pub host: String,
    pub port: u16,
    pub username: String,
    pub database: String,
    pub ssl: bool,
    pub options: ConnectionOptions,
}

impl From<ConnectionConfig> for ConnectionSummary {
    fn from(config: ConnectionConfig) -> Self {
        Self {
            id: config.id,
            name: config.name,
            driver: format!("{:?}", config.driver),
            host: config.host,
            port: config.port,
            username: config.username,
            database: config.database,
            ssl: config.ssl,
            options: config.options,
        }
    }
}

#[derive(Serialize)]
pub struct SchemaDatabase {
    pub database: String,
    pub tables: Vec<String>,
}

#[derive(Serialize)]
pub struct CompletionTable {
    pub schema: String,
    pub name: String,
    pub visible: bool,
    pub columns: Vec<String>,
}

#[derive(Serialize)]
pub struct QueryResultPayload {
    pub columns: Vec<String>,
    pub rows: Vec<Vec<Option<String>>>,
    pub rows_affected: u64,
    pub execution_time_ms: u128,
    pub truncated: bool,
}

#[derive(Serialize)]
pub struct StructurePayload {
    pub columns: Vec<ColumnInfoPayload>,
    pub foreign_keys: Vec<ForeignKeyPayload>,
    pub indexes: Vec<IndexPayload>,
}

impl StructurePayload {
    pub fn new(
        columns: Vec<ColumnInfo>,
        foreign_keys: Vec<ForeignKeyInfo>,
        indexes: Vec<IndexInfo>,
    ) -> Self {
        Self {
            columns: columns
                .into_iter()
                .map(|c| ColumnInfoPayload {
                    name: c.name,
                    data_type: c.data_type,
                    nullable: c.nullable,
                    is_primary_key: c.is_primary_key,
                    auto_increment: c.auto_increment,
                    generated: c.generated,
                    default_value: c.default_value,
                })
                .collect(),
            foreign_keys: foreign_keys
                .into_iter()
                .map(|fk| ForeignKeyPayload {
                    name: fk.name,
                    column: fk.column,
                    referenced_schema: fk.referenced_schema,
                    referenced_table: fk.referenced_table,
                    referenced_column: fk.referenced_column,
                })
                .collect(),
            indexes: indexes
                .into_iter()
                .map(|i| IndexPayload {
                    name: i.name,
                    columns: i.columns,
                    unique: i.unique,
                    primary: i.primary,
                    constraint: i.constraint,
                })
                .collect(),
        }
    }
}

#[derive(Serialize)]
pub struct ColumnInfoPayload {
    pub name: String,
    pub data_type: String,
    pub nullable: bool,
    pub is_primary_key: bool,
    pub auto_increment: bool,
    pub generated: bool,
    pub default_value: Option<String>,
}

#[derive(Serialize)]
pub struct ForeignKeyPayload {
    pub name: String,
    pub column: String,
    pub referenced_schema: String,
    pub referenced_table: String,
    pub referenced_column: String,
}

#[derive(Serialize)]
pub struct IndexPayload {
    pub name: String,
    pub columns: Vec<String>,
    pub unique: bool,
    pub primary: bool,
    pub constraint: bool,
}

#[derive(Deserialize)]
pub struct ConnectionInput {
    pub id: Option<String>,
    pub name: String,
    pub driver: DriverType,
    pub host: String,
    pub port: u16,
    pub username: String,
    pub password: Option<String>,
    pub database: String,
    pub ssl: bool,
    pub save_password: Option<bool>,
    #[serde(default)]
    pub options: ConnectionOptions,
    /// Empty keeps the stored one.
    #[serde(default)]
    pub ssh_secret: String,
}
